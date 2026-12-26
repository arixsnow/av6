/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * int64 hvc_call(uint64 fn, uint64 arg0, uint64 arg1, uint64 arg2)
 * int64 smc_call(uint64 fn, uint64 arg0, uint64 arg1, uint64 arg2)
 *
 * Keep these as functions. Firmware may change x0-x17, and the compiler
 * expects that from a function call, but not from inline assembly.
 */

.global hvc_call
hvc_call:
    hvc         #0
    ret

.global smc_call
smc_call:
    smc         #0
    ret
