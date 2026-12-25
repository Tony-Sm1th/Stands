/*
 * utils.h
 *
 *  Created on: Apr 9, 2026
 *      Author: Tony
 */

#ifndef INC_UTILS_H_
#define INC_UTILS_H_

#include <stdint.h>
#include <stdbool.h>

#define TO_US (SystemCoreClock / 1000000U)

typedef enum {
	START_TIMER = 0,
	CHECK_TIMER = 1
} TimerCmd_t;

// START_TIMER: запомнить текущее значение счётчика тактов DWT->CYCCNT в *pTimer
// CHECK_TIMER: вернуть прошедшее время в микросекундах с момента START_TIMER
//uint32_t Processing_Timer(TimerCmd_t cmd, volatile uint32_t *pTimer);

//#endif /* INC_UTILS_H_ */

//#ifdef UTILS_IMPLEMENTATION

static inline uint32_t Processing_Timer(TimerCmd_t cmd, volatile uint32_t *pTimer) {
	if (cmd == START_TIMER) {
		*pTimer = DWT->CYCCNT;
		return 0;
	} else {
		uint32_t current = DWT->CYCCNT;
		uint32_t elapsed_ticks;

		// Корректный расчёт разности даже при переполнении 32-битного DWT->CYCCNT (раз в ~19.88 с)
		if (current >= *pTimer) {
			elapsed_ticks = current - *pTimer;
		} else {
			elapsed_ticks = (0xFFFFFFFFU - *pTimer) + current + 1U;
		}
		return elapsed_ticks / TO_US;
	}
}
#endif
