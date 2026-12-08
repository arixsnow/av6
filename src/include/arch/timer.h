/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_TIMER_H_
#define _AV6_TIMER_H_

void timer_init(void);
void timer_inithart(void);
int timer_tick(void);

#endif /* _AV6_TIMER_H_ */
