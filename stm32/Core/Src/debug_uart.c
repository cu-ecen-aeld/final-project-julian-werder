#include "debug_uart.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>

/* Bounded waits -- a blocked logger must never stall a task, no matter the
 * task's priority. The mutex now only covers a RAM copy (microseconds). */
#define DEBUG_UART_MUTEX_TIMEOUT_MS 50U
#define DEBUG_UART_HAL_TIMEOUT_MS 50U

/* Logger task: the ONLY code that touches the UART. Callers of debugPrintf()/
 * printf() just copy their text into emu_log_ring and signal it, so logging
 * never blocks a periodic task (a UART send takes ~17 ms per line at 115200
 * baud). It has the lowest application priority, so it only runs when every
 * periodic task is idle. It also wakes every LOGGER_IDLE_WAKE_MS in case a
 * write came from an ISR (which can't signal it). */
#define LOGGER_TASK_STACK_SIZE 256
#define LOGGER_TASK_PRIORITY 1
#define LOGGER_IDLE_WAKE_MS 100U
#define LOGGER_MAX_CHUNK_BYTES 256U

/* Static stdout buffer handed to setvbuf() so newlib never malloc()s one for
 * stdout -- no dynamic allocation reachable from this module. */
#define STDOUT_BUFFER_SIZE 128U
static char stdout_buffer[STDOUT_BUFFER_SIZE];

/* Every logged byte is also copied into this RAM ring so the log can be read
 * over SWD when the ST-LINK virtual COM port isn't available.
 * emu_log_head counts bytes ever written; the byte at position n lives
 * at emu_log_ring[n % EMU_LOG_RING_SIZE]. The host detects overruns. */
#define EMU_LOG_RING_SIZE 16384U
volatile char emu_log_ring[EMU_LOG_RING_SIZE];
volatile uint32_t emu_log_head;

/* Bytes the logger had to skip because the UART fell more than a whole ring
 * behind (readable over SWD). */
volatile uint32_t emu_log_uart_dropped;

static UART_HandleTypeDef *debug_huart = NULL;
static SemaphoreHandle_t uart_mutex    = NULL; /* serialises ring writers */
static StaticSemaphore_t uart_mutex_buffer;
static SemaphoreHandle_t log_ready_semaphore = NULL; /* "new bytes in the ring" */
static StaticSemaphore_t log_ready_semaphore_buffer;
static StaticTask_t logger_task_tcb;
static StackType_t logger_task_stack[LOGGER_TASK_STACK_SIZE];

/**
 * @brief Append len bytes to emu_log_ring and wake the logger task, which
 * sends them to debug_huart. Never touches the UART itself.
 *
 * Writers are serialised by uart_mutex, except in three cases where taking it
 * would be unsafe or meaningless (then the copy is unserialised):
 *   1. uart_mutex == NULL            -- debugUartInit() has not run, or its
 *                                       mutex failed to create.
 *   2. scheduler not yet running     -- only one context can be writing.
 *   3. called from interrupt context -- xSemaphoreTake() is not ISR-safe; the
 *                                       logger's periodic wake picks it up.
 */
static void debugLogWrite(const uint8_t *data, uint16_t len)
{
    if (debug_huart == NULL || data == NULL || len == 0U)
    {
        return;
    }

    const int in_isr       = (xPortIsInsideInterrupt() != pdFALSE);
    const int running      = (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED);
    const int bypass_mutex = (uart_mutex == NULL) || !running || in_isr;

    if (!bypass_mutex)
    {
        if (xSemaphoreTake(uart_mutex, pdMS_TO_TICKS(DEBUG_UART_MUTEX_TIMEOUT_MS)) != pdTRUE)
        {
            /* Could not get the lock within the bound -- drop this line
             * rather than blocking the caller indefinitely. */
            return;
        }
    }

    uint32_t head = emu_log_head;
    for (uint16_t i = 0; i < len; i++)
    {
        emu_log_ring[(head + i) % EMU_LOG_RING_SIZE] = (char)data[i];
    }
    __DMB(); /* data before head, for the logger task and the SWD reader */
    emu_log_head = head + len;

    if (!bypass_mutex)
    {
        xSemaphoreGive(uart_mutex);
    }

    /* Wake the logger. A failed give just means it is already signalled. */
    if (running && !in_isr && log_ready_semaphore != NULL)
    {
        (void)xSemaphoreGive(log_ready_semaphore);
    }
}

/* Drains emu_log_ring to the UART from its own read position. Single
 * consumer, so it needs no lock: it reads emu_log_head (published after the
 * data, see __DMB above) and sends everything up to it in chunks that don't
 * wrap the ring. If writers lapped it, it skips ahead and counts the loss. */
static void loggerTask(void *arg)
{
    (void)arg;
    uint32_t tail = 0;

    for (;;)
    {
        /* Timeout is fine: it is the periodic wake for ISR writes. */
        (void)xSemaphoreTake(log_ready_semaphore, pdMS_TO_TICKS(LOGGER_IDLE_WAKE_MS));

        for (;;)
        {
            const uint32_t head = emu_log_head;
            __DMB();
            if (head == tail)
            {
                break;
            }
            if ((uint32_t)(head - tail) > EMU_LOG_RING_SIZE)
            {
                emu_log_uart_dropped += (uint32_t)(head - tail) - EMU_LOG_RING_SIZE;
                tail = head - EMU_LOG_RING_SIZE;
            }

            const uint32_t start   = tail % EMU_LOG_RING_SIZE;
            uint32_t chunk         = (uint32_t)(head - tail);
            const uint32_t to_wrap = EMU_LOG_RING_SIZE - start;
            if (chunk > to_wrap)
            {
                chunk = to_wrap;
            }
            if (chunk > LOGGER_MAX_CHUNK_BYTES)
            {
                chunk = LOGGER_MAX_CHUNK_BYTES;
            }

            /* Best-effort: a failed/timed-out transmit is dropped rather
             * than retried, so a logging problem can never stall the caller. */
            (void)HAL_UART_Transmit(debug_huart, (const uint8_t *)&emu_log_ring[start],
                                    (uint16_t)chunk, DEBUG_UART_HAL_TIMEOUT_MS);
            tail += chunk;
        }
    }
}

void debugUartInit(UART_HandleTypeDef *huart_in)
{
    debug_huart = huart_in;

    if (debug_huart == NULL)
    {
        return;
    }

    uart_mutex = xSemaphoreCreateMutexStatic(&uart_mutex_buffer);
    /* uart_mutex == NULL (creation failed) is handled by debugLogWrite's
     * bypass path above -- logging still works, just unserialised. */

    /* The logger task sends the ring to the UART. If either fails to create,
     * logging still fills the ring (readable over SWD); only UART output is
     * lost. Creating a task before osKernelStart() is fine. */
    log_ready_semaphore = xSemaphoreCreateBinaryStatic(&log_ready_semaphore_buffer);
    if (log_ready_semaphore != NULL)
    {
        (void)xTaskCreateStatic(loggerTask, "Logger", LOGGER_TASK_STACK_SIZE, NULL,
                                LOGGER_TASK_PRIORITY, logger_task_stack, &logger_task_tcb);
    }

    /* Give stdout a static buffer so newlib never malloc()s one, and make it
     * line-buffered so one printf() call costs one _write() / one ring copy
     * instead of one per character. */
    int setvbuf_status = setvbuf(stdout, stdout_buffer, _IOLBF, sizeof(stdout_buffer));
    if (setvbuf_status != 0)
    {
        /* Best-effort logging, same philosophy as the logger's failed
         * HAL_UART_Transmit above: never fault or halt the firmware over a
         * logging setup failure. Status is checked (not silently discarded)
         * so this decision is explicit. On failure stdout_buffer was not
         * accepted, so newlib falls back to its own buffering strategy for
         * stdout (possibly allocated lazily on first I/O) instead of the
         * static buffer this module exists to provide -- printf()/
         * debugPrintf() still work, just without that guarantee. */
    }
}

int _write(int file, char *ptr, int len)
{
    (void)file;

    if (len <= 0)
    {
        return 0;
    }

    if (ptr == NULL)
    {
        errno = EFAULT;
        return -1;
    }

    debugLogWrite((const uint8_t *)ptr, (uint16_t)len);

    return len;
}

void debugPrintf(const char *fmt, ...)
{
    char buffer[DEBUG_PRINTF_BUFFER_SIZE];
    va_list args;
    int written;

    if (fmt == NULL)
    {
        return;
    }

    va_start(args, fmt);
    written = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);

    if (written <= 0)
    {
        return;
    }

    size_t len = ((size_t)written >= sizeof(buffer)) ? (sizeof(buffer) - 1U) : (size_t)written;

    debugLogWrite((const uint8_t *)buffer, (uint16_t)len);
}
