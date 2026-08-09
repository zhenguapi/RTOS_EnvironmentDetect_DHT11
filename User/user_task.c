#include "stm32f1xx_hal.h"
#include "stdint.h"
#include "stdio.h"
#include "string.h"

/* FreeRTOS 头文件必须在其他 FreeRTOS 模块之前 */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "cmsis_os.h"

/* 用户模块 */
#include "user_task.h"
#include "ESP8266.h"
#include "uart.h"
#include "dht11.h"


extern UART_HandleTypeDef huart1;
extern TIM_HandleTypeDef htim1;
extern osMessageQueueId_t MQTTQueueHandle;
extern osMessageQueueId_t CMDQueueHandle;
extern osSemaphoreId_t SerialSemHandle;


/* ============ 标准做法说明 ============
 * 
 * 【问题分析】
 * 原代码使用全局 Json_Buffer + 指针发送到队列，存在3个安全问题：
 * 1. 竞态条件：vSensorData正在写入时，vMQTTPublish读取可能获得不一致数据
 * 2. 指针悬空：队列中是指针，指向仍在变化的全局缓冲区
 * 3. 数据混乱：多个周期的sprintf互相覆写缓冲区内容
 * 
 * 【标准解决方案】
 * 使用结构体替代指针，通过队列直接传输【整个结构体副本】
 * 优点：
 * ✓ 每条消息有独立内存副本，完全避免竞态条件
 * ✓ 无需互斥锁或临界段保护（消息副本操作是原子的）
 * ✓ 内存安全，无指针悬空问题
 * ✓ FreeRTOS官方推荐模式
 * 
 * 【关键代码改进】
 * 1. 定义MQTT_Message_t结构体（包含温湿度 + JSON字符串）
 * 2. vSensorData：直接在结构体中sprintf，发送【整个结构体】到队列
 * 3. vMQTTPublish：接收完整消息，直接使用json_string字段
 * ============================================ */

/**
 * @brief 传感器数据读取任务 - 标准安全实现
 * @details 每2秒读取一次DHT11，构建消息结构体，发送到MQTT队列
 * @note 结构体通过值传递到队列，避免指针和竞态条件问题
 */
void vSensorData(void *pvParameters)
{
    DHT11_Data sensor_data;
    MQTT_Message_t mqtt_msg;        // ✓ 定义消息结构体（而非全局缓冲区指针）
    const TickType_t xDelay = pdMS_TO_TICKS(2000);
    
    while(DHT11_Write() == DHT11_OK) {
        
        if(DHT11_Read(&sensor_data) == DHT11_OK) {
            
            /* ✓ 【关键改进】在【本地栈上的结构体】中准备数据 */
            mqtt_msg.temperature = sensor_data.temperature;
            mqtt_msg.humidity = sensor_data.humidity;
            // mqtt_msg.timestamp = xTaskGetTickCount();  // 可选：记录时间戳
            
            /* ✓ 直接在结构体的json_string中格式化数据 */
            // snprintf(mqtt_msg.json_string, 
            //          sizeof(mqtt_msg.json_string),
            //          "{\"temp\":%.1f,\"humidity\":%.1f}\r\n",
            //          sensor_data.temperature, 
            //          sensor_data.humidity);
			
            snprintf(mqtt_msg.json_string, 
                     sizeof(mqtt_msg.json_string),
                     "%.1f-%.1f",
                     sensor_data.temperature, 
                     sensor_data.humidity);
            
            /* ✓ 【核心】直接发送【整个结构体】到队列（FreeRTOS会自动复制） */
            /* 这是关键：发送的是结构体本身，不是指针！*/
            // xQueueSend(MQTTQueueHandle, &mqtt_msg, 0);
            osMessageQueuePut(MQTTQueueHandle, &mqtt_msg, 0, 0);
            
            // /* ✓ 调试信息（可选）*/
            // printf("Sensor: T=%.1f°C, H=%.1f%%\r\n", 
            //        sensor_data.temperature, 
            //        sensor_data.humidity);
        }
        
        vTaskDelay(xDelay);  // 非阻塞延时
    }
}

/**
 * @brief MQTT发送任务 - 标准安全实现
 * @details 从队列接收完整的消息结构体，通过ESP8266发送
 * @note 接收到的是结构体的【完整副本】，不存在竞态条件
 */
void vMQTTPublish(void *pvParameters)
{
    MQTT_Message_t recv_msg;        // ✓ 定义接收缓冲区（结构体类型）

	/* ✓ 接收整个消息结构体（而非指针）
	FreeRTOS会自动从队列复制结构体到recv_msg中 */
	if(xQueueReceive(MQTTQueueHandle, &recv_msg, portMAX_DELAY) == pdTRUE) {
		
		/* ✓ 此时recv_msg包含【完整的、一致的数据副本】
			不会被其他任务修改 */
		
		printf("MQTT Publish: %s", recv_msg.json_string);
		
		/* 通过ESP8266发送（json_string已在vSensorData中准备好）*/
		esp8266_Send(recv_msg.json_string);
		
		/* 或者也可以现场格式化（此时数据已是副本，完全安全）*/
		// char mqtt_payload[150];
		// snprintf(mqtt_payload, 
		//          sizeof(mqtt_payload),
		//          "temp:%.1f,humidity:%.1f,ts:%u",
		//          recv_msg.temperature,
		//          recv_msg.humidity,
		//          recv_msg.timestamp);
		
		// esp8266_Send(mqtt_payload);
	}

    // while(1) {

    // }
}

/**
 * @brief LED控制任务 - 从命令队列取数据执行LED控制
 * @details 从CMDQueueHandle接收Command_t结构体，执行相应的LED操作
 * @param pvParameters 任务参数（未使用）
 * 
 * @note 流程：等待队列消息 → 解析命令 → 控制LED
 *       队列中的每条消息都是独立的副本，避免竞态条件
 */
void vLEDControl(void *pvParameters)
{
    Command_t cmd_msg;
    
    /* ✓ 从命令队列接收【整个命令结构体】（阻塞等待）
        如果队列为空，任务会被挂起，不消耗CPU资源 */
        // Receive_ITFlag 接收标志位 没用上 队列可以完成他的功能
    if(osMessageQueueGet(CMDQueueHandle, &cmd_msg, NULL, osWaitForever) == osOK) {
        
        printf("LED Control: %s\r\n", cmd_msg.command);
        char *token = strtok(cmd_msg.command, ","); // strok分割字符串，逗号为分隔符 split
        uint8_t count = 1;
        while (token != NULL) {
            count+=1;
            if (count > 4) {
                break;
            }
            // strtok 参数1 str: 要分割的字符串。在第一次调用时，传入要分割的字符串；后续调用时，传入 NULL，表示继续分割同一个字符串。
            // 返回指向下一个标记的指针。如果没有更多的标记，则返回 NULL
            token = strtok(NULL, ",");
        }
        
        /* ✓ 根据命令字符串控制LED */
        if(strncmp(token, "LED_ON", 6) == 0) {
            HAL_GPIO_WritePin(GPIOB, GPIO_PIN_11, GPIO_PIN_RESET);  // LED亮
            printf(">> LED ON\r\n");
        }
        else if(strncmp(token, "LED_OFF", 7) == 0) {
            HAL_GPIO_WritePin(GPIOB, GPIO_PIN_11, GPIO_PIN_SET);    // LED灭
            printf(">> LED OFF\r\n");
        }
    }
    
}

/**
 * @brief 串口接收任务 - P操作信号量 → 读取数据 → 放入队列
 * @details 
 *   【中断→信号量→队列】标准三层通信模式：
 *   1. UART中断快速响应：仅执行osSemaphorePost（V操作）唤醒此任务
 *   2. 此任务等待信号量：osSemaphoreAcquire（P操作，阻塞）
 *   3. 获得信号量后：解析串口数据，放入队列进行任务间通信
 * 
 * @param pvParameters 任务参数（未使用）
 * 这个函数不会被调用 串口接收字符串、放入队列的逻辑在 HAL_UART_RxCpltCallback 中实现
 * 注意：此处vSerialReceive任务的实现是基于【信号量同步】的设计思路，实际数据处理逻辑在串口接收完成的回调函数中执行。任务本身主要负责等待信号量并从队列中获取数据进行处理。根据实际需求，可以将数据处理逻辑适当调整到任务中，但核心的同步机制仍然是通过信号量实现的，以确保数据安全和系统响应性。
 */
void vSerialReceive(void *pvParameters)
{
    // Command_t cmd_msg;
    osDelay(1);
    // while(1) {
        
    //     /* ✓ P操作：等待信号量（由USART1_IRQHandler中的osSemaphorePost触发）
    //        阻塞等待直到收到信号，定时器节省CPU资源 */
        
    //     //    if(osSemaphoreAcquire(SerialSemHandle, osWaitForever) == osOK) {
            
    //     //     printf(">> SerialRx: Semaphore acquired, processing...\r\n");
            
    //     //     /* ✓ 读取串口缓冲区数据并格式化为命令结构体 */
    //     //     if(Serial_RxFlag != 0) {
                
    //     //         printf(">> Data: %s\r\n", Serial_RxPacket);
                
    //     //         /* 【关键】在获得信号量的临界条件下处理数据
    //     //            此时UART中断不会再次触发信号量，数据访问安全 */
                
    //     //         if(strncmp(Serial_RxPacket, "LED_ON", 6) == 0) {
    //     //             strcpy(cmd_msg.command, "LED_ON");
    //     //             printf(">> Parsed: LED_ON\r\n");
    //     //         }
    //     //         else if(strncmp(Serial_RxPacket, "LED_OFF", 7) == 0) {
    //     //             strcpy(cmd_msg.command, "LED_OFF");
    //     //             printf(">> Parsed: LED_OFF\r\n");
    //     //         }
    //     //         else {
    //     //             strcpy(cmd_msg.command, "UNKNOWN");
    //     //             printf(">> Unknown: %s\r\n", Serial_RxPacket);
    //     //         }
                
    //     //         /* ✓ 发送命令到队列（不阻塞）
    //     //            osMessageQueuePut第4个参数为0表示不阻塞，队列满则返回error */
    //     //         osMessageQueuePut(CMDQueueHandle, &cmd_msg, 0, 0);
                
    //     //         // 清除接收标志和缓冲区
    //     //         Serial_RxFlag = 0;
    //     //         memset(Serial_RxPacket, 0, sizeof(Serial_RxPacket));
    //     //     }
    //     // }
    


    // }

    // uint8_t **Signal = 0;//这里必须是二维指针
    // while(1)
    // {
   
    //     if (xQueueReceive(CMDQueueHandle,*Signal, portMAX_DELAY) == pdPASS)
    //     {
   
    //         //Serial_SendByte(**Signal);
    //         Serical_SendPocket(*Signal);//传入字符或字符串地址
    //         //Led_SetState((Led_State)(**Signal));

    //     }
    //     vTaskDelay(pdMS_TO_TICKS(1000));    // 延时1秒，模拟处理时间
    // }
    
}

