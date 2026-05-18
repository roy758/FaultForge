# STM32F407 CubeMX 配置步骤

## 1. 新建工程

- MCU：STM32F407VGTx（或你的具体型号）
- Project Name：stm32_gateway
- Toolchain：MDK-ARM（Keil）或 Makefile（CLion/GCC）

---

## 2. 时钟配置（RCC）

- RCC → HSE：Crystal/Ceramic Resonator
- Clock Configuration 页面：
  - Input: HSE 8 MHz
  - PLL Source: HSE
  - PLLM=8, PLLN=336, PLLP=2 → VCO=336MHz, SYSCLK=168MHz
  - AHB Prescaler=1 → HCLK=168MHz
  - APB1 Prescaler=4 → PCLK1=42MHz（USART2/3 挂在 APB1）
  - APB2 Prescaler=2 → PCLK2=84MHz（USART1 挂在 APB2）

---

## 3. FreeRTOS（Middleware）

- FREERTOS → Interface：CMSIS_V2
- Config Parameters：
  - TOTAL_HEAP_SIZE：16384（16KB）
  - configTICK_RATE_HZ：1000（1ms tick）
  - configMAX_PRIORITIES：7
  - configUSE_MUTEXES：1
  - configUSE_COUNTING_SEMAPHORES：1
  - configUSE_TASK_NOTIFICATIONS：1

---

## 4. UART 配置

### USART1 → 与 ESP32 通信（PA9=TX, PA10=RX）

- Mode：Asynchronous
- Baud Rate：115200
- Word Length：8 Bits
- Parity：None
- Stop Bits：1
- DMA Settings：
  - 添加 USART1_RX：DMA2 Stream2，方向 Peripheral→Memory，循环模式（Circular），数据宽度 Byte
  - 添加 USART1_TX：DMA2 Stream7，方向 Memory→Peripheral，Normal 模式，数据宽度 Byte
- NVIC Settings：
  - 勾选 USART1 global interrupt（优先级 5）
  - DMA2 Stream2 interrupt（优先级 5）
  - DMA2 Stream7 interrupt（优先级 5）
- 在 USART1 NVIC 页，确认 Global interrupt 已勾选

### USART2 → 调试串口直连上位机（PA2=TX, PA3=RX）

- Mode：Asynchronous
- Baud Rate：115200，8N1
- DMA Settings：
  - 添加 USART2_RX：DMA1 Stream5，Circular，Byte
  - 添加 USART2_TX：DMA1 Stream6，Normal，Byte
- NVIC：勾选 USART2 global interrupt（优先级 6）

---

## 5. GPIO

- PC13：GPIO_Output，推挽，无上下拉，标签：LED

---

## 6. 看门狗 IWDG

- IWDG → Activated
- Prescaler：/256（≈8ms/tick）
- Reload：999 → 超时约 8s（保守设置，任务喂狗间隔 2s）

---

## 7. 生成代码

- Project → Code Generator：
  - 勾选「Generate peripheral initialization as a pair of .c/.h files」
  - 勾选「Keep User Code when re-generating」
- 点击 Generate Code

生成后在 `Core/Src/main.c` 内 `USER CODE BEGIN` 区域填充逻辑。
