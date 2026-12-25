/*
 * USART_cmd.h
 *
 *  Created on: Sep 21, 2024
 *      Author: Tony
 */

#ifndef INC_USART_CMD_H_
#define INC_USART_CMD_H_
//#include "fatfs.h"
#include "main.h"
#include "common.h"
#include "ElecADA.h"
//extern UART_HandleTypeDef huart3;
#define BUFFER_SIZE 200
#define HELP_BUF_SIZE           1792U     // Размер буфера вывода справки ?:
#define UART_ABORT_TIMEOUT_MS   6000U       // Таймаут ожидания освобождения UART DMA перед сбросом
//#define DEFAULT_TIME_UPDATE_MS  1000      // Период вывода в SETTINGS_MODE по умолчанию (мс)

#define CAP_MIN_PF              0.0f      // Нижняя граница ёмкости интегратора (строго > 0 пФ)
#define CAP_MAX_PF              100000.0f // Верхняя граница ёмкости интегратора (пФ)
#define VOLT_MIN_V              0.0f      // Нижняя граница порогового/опорного напряжения (строго > 0 В)
#define VOLT_MAX_V              5.0f      // Верхняя граница порогового/опорного напряжения (строго < 5 В)

extern Testing_t ts;

typedef struct USART_prop {
	uint8_t usart_buf[BUFFER_SIZE];
	uint8_t usart_cnt;
} USART_prop_ptr;
void USART_enable_UARTrx(void);	//set RE/DE for receiving
void USART_enable_UARTtx(void);	//set RE/DE for transmitting
void USART_net_init(UART_HandleTypeDef *huart);
void USART_set_parse_func(void (*func)(void*));
void USART_cmd_RxCpltCallback(void);
void atoh(char *ascii_ptr, char *hex_ptr, int len);
void USART_serial_log(uint8_t *data, uint16_t len, uint8_t direction,
		bool format);
void print_UART(UART_HandleTypeDef *p_uart, const uint8_t *buf, size_t len);

#endif /* INC_USART_CMD_H_ */
