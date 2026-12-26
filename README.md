AV6
===

AV6 is a small UNIX-like Operating System for AArch64, written in C and
assembly. I am making it for fun. It will become a full OS, but it is never
meant to be big. It will only ever support AArch64, and it will always be a
hobby Operating System.

It started out as a straight reimplementation of UNIX V6 for AArch64, and then
we just drifted away. So "V6" is now mostly the name and a fond memory.

So far there is only the kernel. It boots on the QEMU virt machine, uses all
CPUs and runs each program in its own address space. There are no files, signals
or threads yet.

Quick Start
-----------

* Build the kernel: make
* Run it in QEMU: make run (quit with ctrl-a x)
* Run it with 8 CPUs and 2 GB of memory: make run CPUS=8 MEM=2
* Run the tests: make check
* Check the coding style: make check-style
* Run clang-tidy and shellcheck: make tidy

Requirements
------------

* Compiler: aarch64-linux-gnu-gcc (set CROSS for another prefix)
* Emulator: qemu-system-aarch64 (set QEMU for another program)
* make: any version that supports POSIX.1-2024

License
-------

BSD-3-Clause, see LICENSE.
