#include "uart.h"

#include "cmsis_os.h" // Queue handle and method 
#include "queue.h"

extern UART_HandleTypeDef huart1;

extern osMessageQueueId_t CMDQueueHandle;


uint8_t Receive_Mode = Byte;        //接收模式：单字节或数据包
uint8_t Receive_State;              //状态机变量 1:等待数据包开始标志 2:接收数据包内容 3:等待数据包结束标志
uint8_t Receive_Byte[1] = {0};      //接收单字节数据
uint8_t Receive_ITFlag = 0;         //接收标志位//!!!这里单字节接收缓冲一定要用数组形式!!!
uint8_t Receive_PocketData[Receive_Pocket_Max_Len] = {0};   //接收数据包数组
uint16_t Receive_Pocket_Index = 0;  //接收指向

// extern QueueHandle_t xQueueHandle_Usart3;//队列句柄

void Serial_ChangeMode(Serial_Mode Mode)
{  
    Receive_Mode = (uint8_t)Mode;
}

void Serial_SendByte(uint8_t Byte)
{  
    //这里非阻塞发送暂时不能用，否则数据会传输错误，原因暂不明
    //HAL_UART_Transmit_IT(&huart3,&Byte,1);
    HAL_UART_Transmit(&huart1,&Byte,1,HAL_MAX_DELAY);
}

void Serial_SendString(uint8_t *String)
{
    HAL_UART_Transmit(&huart1,String,strlen((const char*)String),HAL_MAX_DELAY);
}

void Serial_SendArray(uint8_t* ArrayData,uint16_t Length)
{   
    HAL_UART_Transmit(&huart1,ArrayData,Length,HAL_MAX_DELAY);
}

void Serical_SendPocket(uint8_t* PocketData)
{
    Serial_SendByte(0xFD);
    Serial_SendArray(PocketData,Receive_Pocket_Index);
    Serial_SendByte(0xFE);
    Serial_SendByte(0xFF);
}
//接收单字节和数据包标志位
uint8_t Serial_GetReceiveFlag(void)
{
    if(Receive_ITFlag == 1)
    {
        Receive_ITFlag = 0;
        return 1;
    }
    return 0;
}



/*
* 接收数据包函数
* 1. 以0xFD开头，0xFE结尾，0xFF为校验字节的格式接收数据包
* 2. 接收完成后设置Receive_ITFlag标志位，供任务层读取数据
* 3. 数据包内容存储在Receive_PocketData数组中，长度由Receive_Pocket_Index指示
* 4. 具体的数据处理逻辑在任务层实现，此处仅负责接收和存储数据包
* 
* 注释掉是因为 实际在串口中断使用hal库实现的接收函数接收 没有调用Serial_ReceivePocket函数，而是直接在中断回调函数中处理接收逻辑，设置Receive_ITFlag标志位
* 这样做的原因是hal库的接收函数会自动调用中断回调函数，而在回调函数中可以直接处理接收到的数据，避免了在中断中调用复杂的函数，提高了效率和响应速度
*/
// //单字节数据
// uint8_t Serial_ReceiveByte(void)
// {
   
//     return Receive_Byte[0];
// }
// //数据包数据
// void Serial_ReceivePocket(uint8_t *PocketArray)
// {
   
//     uint8_t i = 0;
//     Receive_GetDataState = 0;
//     for (i = 0; Receive_PocketData[i] != '\0'; i ++)
//     {
   
//         PocketArray[i] = Receive_PocketData[i];
//     }
// }



//数据包长度
uint16_t Serial_GetPocketLength(void)
{
    return Receive_Pocket_Index;
}



/**
  * @brief  printf函数支持
  */
int fputc(int ch, FILE *f)
{
	HAL_UART_Transmit(&huart1, (uint8_t*)&ch, 1, 10);
	return ch;
}

/*
重定义HAL_UART_RxCpltCallback函数，处理串口接收完成的中断回调
需要使能 HAL_UART_Receive_IT(&huart1, &rx_data, 1);
*/

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
   
    if(huart->Instance == USART1)
    {
        /*
        单字节 和 数据包模式
        */
        switch(Receive_Mode)
        {
        case Byte:
            Receive_ITFlag = 1;
            // xQueueSendToBackFromISR(CMDQueueHandle,&Receive_Byte,0);
            osMessageQueuePut(CMDQueueHandle, &Receive_Byte, 0, 0); // 将接收到的字节发送到消息队列 这个函数会自动判断是否在中断上下文中，并且正确处理调度
            
        break;
        case Pocket:
                /**
                 * USART1_IRQHandler - USART1 接收中断处理程序（基于简单状态机解析以 "+" 起始并以 CRLF 结束的数据包）
                 *
                 * 行为概述：
                 * - 在 USART1 接收到字节（RXNE）时被调用，读取一个字节并根据内部状态机处理。
                 * - 使用两个静态局部变量维护状态：
                 *     RxState: 当前解析状态（0 = 空闲/等待起始字符 '+' 且前一包已被处理，
                 *                         1 = 接收数据直到遇到 '\r'，
                 *                         2 = 收到 '\r' 后等待 '\n' 完成包）
                 *     pRxPacket: 当前写入 Serial_RxPacket 缓冲区的索引
                 * - 当处于状态 0 且接收到字符 '+' 且全局标志 Serial_RxFlag == 0（表示上一个包已被处理或可接收新包）时，
                 *   切换到状态 1 并将 pRxPacket 归零开始接收。
                 * - 在状态 1 时，普通字节被写入 Serial_RxPacket[pRxPacket++]；若遇到 '\r' 则切换到状态 2。
                 * - 在状态 2 时，若接收到 '\n'，表示包结束：
                 *     - 在当前索引位置写入终结符 '\0'，
                 *     - 将全局标志 Serial_RxFlag 置 1（通知上层有完整数据包可读），
                 *     - 将状态复位为 0，准备接收下一个包。
                 * - 每次处理完接收字节后清除 USART_RXNE 中断挂起位。
                 *
                 * 依赖 / 影响的外部符号：
                 * - 读取函数：USART_ReceiveData(USART1)
                 * - 中断检查/清除：USART_GetITStatus / USART_ClearITPendingBit
                 * - 全局缓冲与标志：Serial_RxPacket[]（用于存放接收的数据包），Serial_RxFlag（包可用标志）
                 *
                 * 重要注意事项：
                 * - 该实现假设上层在 Serial_RxFlag 被置 1 后会及时清零以允许接收新包。
                 * - 仅处理以 '+' 开头且以 CRLF ("\r\n") 结尾的消息，其他情况会被忽略或导致状态机等待。
                 */
								 
                if(Receive_State == 0) // 当前状态为等待包开始
                {
//                    if (Receive_Byte[0] == '+' && Receive_ITFlag == 0) 
                    if (Receive_Byte[0] == '+') 
                    // 且接收到包起始标志"start" 且上一个包已被处理（Receive_ITFlag == 0）时，进入接收数据状态
                    {
                        // 重置索引 '+' 作为包起始标志不存储到数据数组中 起始标志可以自定义 根据实际需求修改
                        Receive_Pocket_Index = 0;
                        Receive_State = 1; // 进入接收数据状态
                    }
                }
                else if(Receive_State == 1) // 接收数据状态
                {
                     if(Receive_Byte[0] == '\r') // 接收到包结束标志"\r"时，设置接收完成标志并进入等待包开始状态
                        Receive_State = 2;
                     else
                     {
                        Receive_PocketData[Receive_Pocket_Index] = Receive_Byte[0];
                        Receive_Pocket_Index++;
                     }
                     if(Receive_Pocket_Index >= Receive_Pocket_Max_Len) // 如果接收数据超过最大长度，强制结束当前包并进入等待包开始状态
                     {
                        // Receive_ITFlag = 1; // 可以选择是否设置接收完成标志，或者直接丢弃数据进入等待状态
                        // 这里设置Flag=1 就相当于 丢弃了超出数据包长度的数据，并通知上层有数据可读
                        // 不设置flag 就是 超出接收最大长度时 直接丢弃所有数据且不通知
                        Receive_PocketData[Receive_Pocket_Index] = '\0'; 
                        Receive_State = 0;
//                        xQueueSendToBackFromISR(CMDQueueHandle,&Receive_PocketData,0); // 可以选择是否通知上层有数据可读，或者直接丢弃数据进入等待状态
                        osMessageQueuePut(CMDQueueHandle, &Receive_PocketData, 0, 0); // 通知上层有数据可读，发送数据包到消息队列 这个函数会自动判断是否在中断上下文中，并且正确处理调度
                     }
                }
                else if(Receive_State == 2) // 等待包结束状态
                {
                    if(Receive_Byte[0] == '\n') // 接收到包结束标志"\n"时，设置接收完成标志并进入等待包开始状态
                    {
                        Receive_ITFlag = 1; // 设置接收完成标志，通知上层有数据可读 
                        Receive_PocketData[Receive_Pocket_Index] = '\0';
                        Receive_State = 0; // 设置接收完成标志并进入等待包开始状态
                        // xQueueSendToBackFromISR(CMDQueueHandle,&Receive_PocketData,0); // 通知上层有数据可读，发送数据包到队列
                        osStatus_t status = osMessageQueuePut(CMDQueueHandle, &Receive_PocketData, 0, 0); // 通知上层有数据可读，发送数据包到消息队列 这个函数会自动判断是否在中断上下文中，并且正确处理调度
                        if (status != osOK) {
                            // 记录错误或调试
                            printf(">> Error: Failed to send message to queue (status: %d)\r\n", status);
                        }
                    }
                }
        break;
        }
        HAL_UART_Receive_IT(&huart1,Receive_Byte,1);//使能中断函数，每次使用完就要调用
    }
}

