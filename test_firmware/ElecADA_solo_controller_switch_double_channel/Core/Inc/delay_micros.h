#ifndef __DELAY_US_H__
#define __DELAY_US_H__

#ifdef __cplusplus
extern "C" {
#endif

	/******************************************************************************/
	/* Подключение заголовочных файлов используемых модулей */
#include "main.h"

//#define DWT_CONTROL *(volatile unsigned long *)0xE0001000
//#define SCB_DEMCR   *(volatile unsigned long *)0xE000EDFC

	/******************************************************************************/
	/* inline func */
	__STATIC_INLINE void DWT_Init(void) {
		DWT->LAR = 0xC5ACCE55;

		CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk; // разрешаем использовать счётчик
		DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;   // запускаем счётчик
	}

	__STATIC_INLINE void delay_us(uint32_t us) {
	    uint32_t start_tic = DWT->CYCCNT;
	    uint32_t us_count_tic = us * (SystemCoreClock / 1000000U);

	    while ((DWT->CYCCNT - start_tic) < us_count_tic)
	        ;
	}

#ifdef __cplusplus
}
#endif
#endif //__DELAY_US_H__
	/*******************************  END OF FILE  ********************************/
