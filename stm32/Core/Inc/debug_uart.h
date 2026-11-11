#ifndef DEBUG_UART_H
#define DEBUG_UART_H

#include "stm32h7xx_hal.h"

/*
 * Debug logging over the ST-LINK virtual COM port (USART3, brought up by
 * BSP_COM_Init() in main.c). Note the ordering: debugUartInit() itself is
 * called *before* BSP_COM_Init() (see main.c's RTOS_EVENTS block) -- that is
 * safe because debugUartInit() performs no UART I/O of its own (see its doc
 * comment below). What actually has to hold is that BSP_COM_Init() has
 * completed before the *first real log call*, and it has: every task starts
 * logging only after osKernelStart(), which runs after BSP_COM_Init().
 *
 * This module retargets newlib's _write() so plain printf()/puts() work out
 * of the box, and additionally exposes debugPrintf() for safe use from
 * multiple concurrent FreeRTOS tasks.
 *
 * ---------------------------------------------------------------------------
 * printf() vs debugPrintf() -- which one to use
 * ---------------------------------------------------------------------------
 * Plain printf()/puts() are fine for single-task use and for anything logged
 * before the scheduler starts, and each call is flushed to the UART
 * atomically (see buffering, below). But configUSE_NEWLIB_REENTRANT is OFF
 * in this project, so every task shares one stdout FILE object and newlib's
 * internal state: two tasks inside vfprintf() at the same time can corrupt
 * that shared state *before* _write() is ever reached. The UART mutex in
 * debug_uart.c cannot prevent that -- it only serialises the _write() calls
 * themselves, once they happen.
 *
 * debugPrintf() is the one to use from more than one task: it formats into a
 * small stack-local buffer with vsnprintf() (fully reentrant, no shared
 * state) and then queues that buffer under the same mutex/timeout policy
 * as _write(), so a whole line goes out atomically with no risk of two tasks
 * interleaving mid-format.
 *
 * ---------------------------------------------------------------------------
 * Output path: non-blocking
 * ---------------------------------------------------------------------------
 * Neither debugPrintf() nor printf() touches the UART. They copy the text into
 * emu_log_ring (RAM, also readable over SWD) and signal a
 * lowest-priority logger task, which alone sends the ring to the UART. So a
 * log call costs a vsnprintf() plus a RAM copy, never a UART wait. If the UART
 * falls a whole ring behind, the oldest bytes are skipped for the UART only
 * and counted in emu_log_uart_dropped.
 *
 * ---------------------------------------------------------------------------
 * Buffering
 * ---------------------------------------------------------------------------
 * stdout is set line-buffered (_IOLBF) with a static buffer supplied by this
 * module, so newlib never malloc()s one. Consequence: printf() output
 * without a trailing '\n' will NOT appear until either the buffer fills or
 * fflush(stdout) is called. This is deliberate -- it is what buys one
 * HAL_UART_Transmit() (and one mutex take) per log line instead of one per
 * character -- but it is the single most common "my printf did nothing"
 * surprise, so: end format strings with '\n', or call fflush(stdout)
 * explicitly when you need output before that.
 *
 * ---------------------------------------------------------------------------
 * No floating point
 * ---------------------------------------------------------------------------
 * The link does NOT pass -u _printf_float (a deliberate code-size decision
 * outside this module's scope), so newlib-nano's printf family does not
 * support %f / %g / %e. Scale to integers instead (e.g. log millivolts
 * instead of volts).
 */

/* Longest line debugPrintf() formats before truncating. Kept small because
 * it lives on the caller's stack and task stacks here are small. */
#define DEBUG_PRINTF_BUFFER_SIZE 256U

/**
 * @brief Bind the debug UART and prepare stdout for line-buffered printf().
 *
 * Performs no I/O of its own -- it only stores huart_in's pointer, creates a
 * static mutex, the logger task and its signal, and calls setvbuf() -- so it
 * is safe to call *before*
 * huart_in's peripheral is initialised (its clocks enabled and GPIOs
 * configured -- BSP_COM_Init() does this for COM1/USART3 in main.c). This
 * program does exactly that: debugUartInit() runs in main.c's RTOS_EVENTS
 * block, ahead of BSP_COM_Init(). What must actually be true is that the
 * peripheral is initialised, and this function has already run, before the
 * *first real log call* -- guaranteed here because all logging happens after
 * osKernelStart(), which runs after BSP_COM_Init(). Call once, before any
 * task that logs concurrently is started.
 *
 * @param huart_in Handle of an already-initialised UART peripheral. Ownership
 *                 stays with the caller; this module only stores the
 *                 pointer. Passing NULL disables logging: _write() and
 *                 debugPrintf() then silently discard all output instead of
 *                 touching hardware.
 */
void debugUartInit(UART_HandleTypeDef *huart_in);

/**
 * @brief Format and transmit one line, safely callable from any task.
 *
 * Formats into a small stack-local buffer (DEBUG_PRINTF_BUFFER_SIZE bytes)
 * with vsnprintf() -- reentrant, no shared state -- then transmits the
 * result under the same mutex/timeout policy as the retargeted _write().
 * Truncates cleanly if the formatted line does not fit. Never asserts,
 * blocks indefinitely, or faults the caller -- a failed or timed-out
 * transmit just drops the line.
 *
 * @param fmt printf-style format string (checked by the compiler).
 */
void debugPrintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* DEBUG_UART_H */
