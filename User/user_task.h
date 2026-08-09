#ifndef __USER_TASK_H
#define __USER_TASK_H

#include <stdint.h>
#include "cmsis_os2.h"
#include "queue.h"
#include "semphr.h"
#include "uart.h"
#include "task.h"

/* ============== 数据结构定义 ============== */

/* 标准做法：传感器消息结构体（直接通过队列传输） */
typedef struct {
    float temperature;          // 温度（℃）
    float humidity;             // 湿度（%RH）
    // uint32_t timestamp;         // 时间戳（可选）
    char json_string[100];      // JSON格式字符串（已格式化）
} MQTT_Message_t;


/* 命令结构 */
typedef struct {
    char command[Receive_Pocket_Max_Len];       // 命令字符串 "LED_ON" / "LED_OFF"
} Command_t;

/* ============== 队列模板/变量 ============== */
// extern QueueHandle_t xCommandQueue;      // 命令队列（串口 → LED控制）
// extern QueueHandle_t xDataQueue;         // 数据队列（DHT11数据暂存）
// extern QueueHandle_t xMQTTQueue;         // MQTT队列（DHT11 → ESP8266）

// /* ============== 信号量/通知 ============== */
// extern SemaphoreHandle_t xSerialSemaphore;  // 串口中断信号量

/* ============== 串口接收缓存 ============== */
// extern char Serial_RxPacket[50];
// extern uint8_t Serial_RxFlag;

// /* ============== 任务句柄 ============== */
// extern TaskHandle_t xSensorTaskHandle;

/* ============== 任务函数声明 ============== */
void vSensorData(void *argument);
void vMQTTPublish(void *argument);
void vSerialReceive(void *argument);
void vLEDControl(void *argument);

#endif
