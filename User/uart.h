#ifndef __UART_H
#define __UART_H

#include <stdio.h>
#include <string.h>
#include "stm32f1xx_hal.h"


#define Receive_Pocket_Max_Len  100

typedef enum {
    Byte = 0,
    Pocket = 1,
} Serial_Mode;

void Serial_ChangeMode(Serial_Mode Mode);
void Serial_SendByte(uint8_t Byte);
void Serial_SendString(uint8_t *String);
void Serial_SendArray(uint8_t* ArrayData,uint16_t Length);
void Serical_SendPocket(uint8_t* PocketData);
uint8_t Serial_GetReceiveFlag(void);
uint16_t Serial_GetPocketLength(void);


int fputc(int ch, FILE *f);

#endif /* __UART_H */
