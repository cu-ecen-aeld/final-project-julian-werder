# AESD Final Project: CAN Logger Gateway

A CAN bus logger and network gateway on a Raspberry Pi 3 Model B+ running a custom Buildroot image. A custom kernel
module captures every frame from the Linux CAN stack, timestamps it, and stores it in a ring buffer exposed as a
character device. A userspace daemon writes the frames to a log file on the SD card and streams them live to multiple
TCP clients. CAN hardware is a Waveshare RS485 CAN HAT connected over SPI, with a NUCLEO-H723ZG sending test traffic.

The project is split by board. `stm32` holds the NUCLEO-H723ZG firmware that emulates the car's CAN bus, and `rpi`
holds the Raspberry Pi side: the Buildroot setup, kernel module, daemon and client.

See the [Project Overview](https://github.com/cu-ecen-aeld/final-project-julian-werder/wiki/Project-Overview) for the
project plan, and the [Schedule](https://github.com/cu-ecen-aeld/final-project-julian-werder/wiki/Schedule) for sprint
status.
