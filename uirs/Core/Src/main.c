/* USER CODE BEGIN Header */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "ili9488.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
// Параметры сетки для альбомной ориентации (480x320)
  #define GRID_X_START 20
  #define GRID_X_END 459
  #define GRID_Y_START 20
  #define GRID_Y_END 301
  #define GRID_COLS 9
  #define GRID_ROWS 9
  #define DAC_DATA_SIZE (GRID_X_END - GRID_X_START + 1)  // размер массива данных для ЦАП
  #define SIGNAL_LENGTH (GRID_X_END - GRID_X_START + 1)
  #define LINE_HALF_THICKNESS 1 //Полутолщина линии (1 => толщина 3 пикселя; 2 => толщина 5 пикселей)

  #define NEW_CONSTAINT_FOR_GITHUB 867
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
DAC_HandleTypeDef hdac;
DMA_HandleTypeDef hdma_dac1;
SPI_HandleTypeDef hspi1;
TIM_HandleTypeDef htim8;
/* USER CODE BEGIN PV */
uint16_t rawX, rawY;
uint8_t buf[50];

// Данные для ЦАП
uint16_t dacData[DAC_DATA_SIZE];  // Массив данных для ЦАП (высота сигнала в каждом столбце)
uint16_t maxSignalHeight;  // Максимальная высота сигнала (высота сетки в пикселях)
uint16_t signalY[SIGNAL_LENGTH]; // Массив Y-координат для каждой X-позиции
// Последняя позиция стилуса для интерполяции
static int16_t lastDisplayX = -1;
static int16_t lastDisplayY = -1;
static const int16_t MAX_INTERP_GAP = 10; // макс. число столбцов для интерполяции

// Управление частотой сигнала
#define INIT_FREQ_HZ 1000U   // Начальная частота 1 кГц
#define MIN_FREQ_HZ 1000U    // Минимальная частота 1 кГц
#define MAX_FREQ_HZ 25000U  // Максимальная частота 25 кГц
#define FREQ_STEP_HZ 1000U   // Шаг изменения частоты 1 кГц
volatile uint32_t currentWaveFreqHz = INIT_FREQ_HZ;
volatile uint32_t lastButton1TickMs = 0;
volatile uint32_t lastButton2TickMs = 0;
volatile uint8_t prevButton1State = 1; // pull-up, 1 = не нажата
volatile uint8_t prevButton2State = 1;
volatile uint8_t btn1Now = 0; // для отладки
volatile uint8_t btn2Now = 0; // для отладки
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_SPI1_Init(void);
static void MX_DAC_Init(void);
static void MX_TIM8_Init(void);
/* USER CODE BEGIN PFP */
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

// Проверка является ли пиксель частью сетки
uint8_t isGridPixel(uint16_t x, uint16_t y) {
    // Проверка координат в рабочей области
    if (x < GRID_X_START || x > GRID_X_END || y < GRID_Y_START || y > GRID_Y_END) {
        return 0;
    }
    
    // Проверка вертикальных линий
    for (int i = 0; i < GRID_COLS; i++) {
        int gridX = GRID_X_START + (GRID_X_END - GRID_X_START) * i / (GRID_COLS - 1);
        if (x == gridX) {
            return 1; // Это вертикальная линия сетки
        }
    }
    
    // Проверка горизонтальных линий
    for (int i = 0; i < GRID_ROWS; i++) {
        int gridY = GRID_Y_START + (GRID_Y_END - GRID_Y_START) * i / (GRID_ROWS - 1);
        if (y == gridY) {
            return 1; // Это горизонтальная линия сетки
        }
    }
    
    return 0; // Это не сетка
}

// Восстановление пикселя сетки или фона
void restorePixel(uint16_t x, uint16_t y) {
    // Проверяем, что координаты в пределах области сетки
    if (x < GRID_X_START || x > GRID_X_END || y < GRID_Y_START || y > GRID_Y_END) {
        return;
    }
    
    if (isGridPixel(x, y)) {
        drawPixel(x, y, ILI9488_WHITE); // Восстанавливаем сетку
    } else {
        drawPixel(x, y, ILI9488_DARKCYAN); // Восстанавливаем фон
    }
}

// Извлечения значения ЦАП
uint16_t getSignalHeightInColumn(uint16_t columnX) {
    // Проверяем, что столбец в пределах сетки
    if (columnX < GRID_X_START || columnX > GRID_X_END) {
        return 0;
    }
    
    // Получаем Y-координату сигнала для данного X
    uint16_t columnIndex = columnX - GRID_X_START;
    if (columnIndex >= SIGNAL_LENGTH) {
        return 0;
    }
    
    uint16_t signalY_value = signalY[columnIndex];
    
    // Вычисляем высоту от верхней границы сетки до сигнала (инвертированно)
    // Когда signalY = GRID_Y_END (низ сетки), height = 0 → ЦАП = 0В
    // Когда signalY = GRID_Y_START (верх сетки), height = maxSignalHeight → ЦАП = 3В
    uint16_t height = GRID_Y_END - signalY_value;
    
    // Ограничиваем максимальной высотой
    if (height > maxSignalHeight) {
        height = maxSignalHeight;
    }
    
    return height;
}

// Функция для обновления всех данных ЦАП
void updateDACData(void) {
    for (uint16_t x = GRID_X_START; x <= GRID_X_END; x++) {
        uint16_t columnIndex = x - GRID_X_START;
        uint16_t heightPixels = getSignalHeightInColumn(x);
        // Масштабирование пикселей по вертикали в 12-битное значение
        uint32_t value12 = ((uint32_t)heightPixels * 4095U) / (uint32_t)maxSignalHeight;
        if (value12 > 4095U) {
            value12 = 4095U;
        }
        dacData[columnIndex] = (uint16_t)value12;
    }
}

// Обновление одного элемента данных ЦАП по индексу столбца
static inline void updateDACDataAtIndex(uint16_t columnIndex) {
    if (columnIndex >= SIGNAL_LENGTH) return;
    uint16_t x = GRID_X_START + columnIndex;
    uint16_t heightPixels = getSignalHeightInColumn(x);
    uint32_t value12 = ((uint32_t)heightPixels * 4095U) / (uint32_t)maxSignalHeight;
    if (value12 > 4095U) value12 = 4095U;
    dacData[columnIndex] = (uint16_t)value12;
}

// Утолщение линии сигнала
static inline void drawThickPixel(uint16_t x, uint16_t centerY) {
    int16_t yStart = (int16_t)centerY - LINE_HALF_THICKNESS;
    int16_t yEnd = (int16_t)centerY + LINE_HALF_THICKNESS;
    if (yStart < (int16_t)GRID_Y_START) yStart = GRID_Y_START;
    if (yEnd > (int16_t)GRID_Y_END) yEnd = GRID_Y_END;
    for (int16_t y = yStart; y <= yEnd; y++) {
        drawPixel(x, (uint16_t)y, ILI9488_GREEN);
    }
}

// Восстанавление пикселей после толстой линии
static inline void restoreThickPixel(uint16_t x, uint16_t centerY) {

    int16_t yStart = (int16_t)centerY - LINE_HALF_THICKNESS;
    int16_t yEnd = (int16_t)centerY + LINE_HALF_THICKNESS;
    if (yStart < (int16_t)GRID_Y_START) yStart = GRID_Y_START;
    if (yEnd > (int16_t)GRID_Y_END) yEnd = GRID_Y_END;
    for (int16_t y = yStart; y <= yEnd; y++) {
        restorePixel(x, (uint16_t)y);
    }
}

// Установка частоты повторения формы: f_trigger = Nточек * waveformHz
static void SetWaveformFrequency(uint32_t waveformHz)
{
    if (waveformHz == 0U) waveformHz = 1U;
    const uint32_t pointsPerCycle = (uint32_t)DAC_DATA_SIZE;
    uint64_t desiredTriggerHz = (uint64_t)pointsPerCycle * (uint64_t)waveformHz;

    // TIM8 clock: 180 MHz (APB2 timer clock в текущей конфигурации)
    const uint64_t timClkHz = 180000000ULL;

    // Вычисляем количество тактов на один период триггера
    uint64_t ticksPerUpdate = timClkHz / desiredTriggerHz;
    if (ticksPerUpdate == 0ULL) ticksPerUpdate = 1ULL;

    // Подбираем PSC так, чтобы ARR был в разумном диапазоне (минимум 10 для точности)
    uint32_t psc = 0;
    uint64_t minTicks = 10ULL; // Минимальное количество тактов для точности

    if (ticksPerUpdate < minTicks) {
        // Слишком высокая частота - нужен предделитель
        // psc должен быть таким, чтобы ticksPerUpdate * (psc+1) >= minTicks
        psc = (uint32_t)((minTicks + ticksPerUpdate - 1ULL) / ticksPerUpdate) - 1UL;
        if (psc > 0xFFFFUL) psc = 0xFFFFUL;
    } else if (ticksPerUpdate > 65536ULL) {
        // Слишком низкая частота - нужен предделитель для умещения в 16 бит
        psc = (uint32_t)((ticksPerUpdate - 1ULL) / 65536ULL);
        if (psc > 0xFFFFUL) psc = 0xFFFFUL;
    }

    // Частота после предделителя
    uint64_t timerFreq = timClkHz / ((uint64_t)psc + 1ULL);

    // ARR = (timerFreq / desiredTriggerHz) - 1
    uint64_t arr64 = (timerFreq / desiredTriggerHz);
    if (arr64 == 0ULL) arr64 = 1ULL;
    else arr64 -= 1ULL;

    // Ограничиваем 16 битами и минимальным значением 1
    uint32_t arr = (uint32_t)arr64;
    if (arr > 0xFFFFUL) arr = 0xFFFFUL;
    if (arr < 1U) arr = 1U; // Минимум ARR = 1 для корректной работы таймера

    __HAL_TIM_DISABLE(&htim8);
    __HAL_TIM_SET_PRESCALER(&htim8, psc);
    __HAL_TIM_SET_AUTORELOAD(&htim8, arr);
    __HAL_TIM_SET_COUNTER(&htim8, 0);
    __HAL_TIM_ENABLE(&htim8);
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_SPI1_Init();
  MX_DAC_Init();
  MX_TIM8_Init();
  /* USER CODE BEGIN 2 */
  HAL_GPIO_WritePin(TOUCH_CS_GPIO_Port, TOUCH_CS_Pin, GPIO_PIN_SET);
  __HAL_SPI_ENABLE(&hspi1);
  ILI9488_Init();//инициализация работы дисплея
  fillScreen(ILI9488_DARKCYAN);//заливка всего экрана тёмно-бирюзовым цветом


  // Отрисовка сетки
  for (int i = 0; i < GRID_COLS; i++) {
      int x = GRID_X_START + (GRID_X_END - GRID_X_START) * i / (GRID_COLS - 1);
      drawLine(x, GRID_Y_START, x, GRID_Y_END, ILI9488_WHITE);
  }
  for (int i = 0; i < GRID_ROWS; i++) {
      int y = GRID_Y_START + (GRID_Y_END - GRID_Y_START) * i / (GRID_ROWS - 1);
      drawLine(GRID_X_START, y, GRID_X_END, y, ILI9488_WHITE);
  }

  // Начальное значение сигнала - низ сетки (для однополярного сигнала, начинающегося с 0В)
  const int gridBottomY = GRID_Y_END;

  // Заполняем начальные значения (низ сетки = 0В на ЦАП)
  for (int x = 0; x < SIGNAL_LENGTH; x++) {
      signalY[x] = 320/2;
  }

  // Отрисовка начального сигнала (утолщённая линия внутри сетки)
  for (int x = 0; x < SIGNAL_LENGTH; x++) {
      drawThickPixel(GRID_X_START + x, signalY[x]);
  }

  // Инициализация данных для ЦАП
  maxSignalHeight = GRID_Y_END - GRID_Y_START;  // Максимальная высота = высота сетки
  updateDACData();  // Обновляем данные ЦАП для начального сигнала

  // Запуск ЦАП с DMA (циклический вывод массива) и таймера-генератора триггера
  HAL_StatusTypeDef dacStatus = HAL_DAC_Start_DMA(&hdac, DAC_CHANNEL_1, (uint32_t*)dacData, DAC_DATA_SIZE, DAC_ALIGN_12B_R);
  HAL_StatusTypeDef timStatus = HAL_TIM_Base_Start(&htim8);

  // Установка начальной частоты
  SetWaveformFrequency(INIT_FREQ_HZ);

  HAL_Delay(300);
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
	  // Чтение касания (медленный SPI)
      HAL_SPI_DeInit(&hspi1);
      // Ускорение SPI
      hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_64;
      HAL_SPI_Init(&hspi1);
      __HAL_SPI_ENABLE(&hspi1);
      // Двойное чтение тача для подавления шумов
      uint16_t touchX1, touchY1, touchX2, touchY2;
      XPT2046_ReadTouch(&touchX1, &touchY1);
      XPT2046_ReadTouch(&touchX2, &touchY2);
      uint16_t touchX = (touchX1 + touchX2) / 2;
      uint16_t touchY = (touchY1 + touchY2) / 2;

      // Возврат быстрого SPI
      HAL_SPI_DeInit(&hspi1);
      hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4;
      HAL_SPI_Init(&hspi1);
      __HAL_SPI_ENABLE(&hspi1);

      // Детект касания: игнорируем шумы по краям диапазона
      // Порог по диапазону и согласованности выборок (подавление ложных срабатываний)
      uint8_t samplesClose = ((touchX1 > 50 && touchX1 < 4000 && touchY1 > 50 && touchY1 < 4000) &&
                              (touchX2 > 50 && touchX2 < 4000 && touchY2 > 50 && touchY2 < 4000) &&
                              (abs((int)touchX1 - (int)touchX2) < 80) &&
                              (abs((int)touchY1 - (int)touchY2) < 80));
      uint8_t isTouched = samplesClose;
      if (isTouched) {
          // Преобразование координат из книжной в альбомную ориентацию
          uint16_t displayX = 480 -(uint32_t)touchY * 480 / 4096;
          uint16_t displayY = 320 -(uint32_t)touchX * 320 / 4096;

          // Ограничение координат областью сетки
          displayX = (displayX < GRID_X_START) ? GRID_X_START : displayX;
          displayX = (displayX > GRID_X_END) ? GRID_X_END : displayX;
          displayY = (displayY < GRID_Y_START) ? GRID_Y_START : displayY;
          displayY = (displayY > GRID_Y_END) ? GRID_Y_END : displayY;

          // Обновление сигнала с интерполяцией
          uint16_t currIndex = displayX - GRID_X_START;
          if (currIndex < SIGNAL_LENGTH) {
              if (lastDisplayX >= (int16_t)GRID_X_START && lastDisplayX <= (int16_t)GRID_X_END && lastDisplayY >= (int16_t)GRID_Y_START && lastDisplayY <= (int16_t)GRID_Y_END) {
                  int16_t prevIndex = (int16_t)lastDisplayX - (int16_t)GRID_X_START;
                  int16_t start = prevIndex;
                  int16_t end = (int16_t)currIndex;
                  if (start > end) {
                      int16_t tmp = start; start = end; end = tmp;
                  }
                  int16_t dx = end - start;
                  // Если скачок слишком большой — считаем началом нового штриха, чтобы не проводить длинную прямую
                  if (dx > MAX_INTERP_GAP) {
                      uint16_t xcol = GRID_X_START + currIndex;
                      uint16_t oldY = signalY[currIndex];
                      restoreThickPixel(xcol, oldY);
                      signalY[currIndex] = displayY;
                      drawThickPixel(xcol, signalY[currIndex]);
                      updateDACDataAtIndex(currIndex);
                      lastDisplayX = displayX;
                      lastDisplayY = displayY;
                      // Пропускаем интерполяцию для большого скачка
                      goto after_draw;
                  }
                  int16_t y0 = lastDisplayY;
                  int16_t y1 = displayY;
                  for (int16_t i = start; i <= end; i++) {
                      // Линейная интерполяция по Y
                      int32_t num = (int32_t)(i - start) * (int32_t)(y1 - y0);
                      int16_t yi = (int16_t)(y0 + (dx ? (num / dx) : 0));

                      // Ограничение внутри сетки
                      if (yi < (int16_t)GRID_Y_START) yi = GRID_Y_START;
                      if (yi > (int16_t)GRID_Y_END) yi = GRID_Y_END;

                      // Восстановить старую утолщённую черту и нарисовать новую
                      uint16_t xcol = GRID_X_START + i;
                      uint16_t oldY = signalY[i];
                      restoreThickPixel(xcol, oldY);
                      signalY[i] = (uint16_t)yi;
                      drawThickPixel(xcol, signalY[i]);

                      // Точечно обновить данные для ЦАП
                      updateDACDataAtIndex((uint16_t)i);
                  }
              } else {
              // Первая точка без предыдущей: просто обновляем текущую колонку
                  {
                      uint16_t xcol = GRID_X_START + currIndex;
                      uint16_t oldY = signalY[currIndex];
                      restoreThickPixel(xcol, oldY);
                      signalY[currIndex] = displayY;
                      drawThickPixel(xcol, signalY[currIndex]);
                      updateDACDataAtIndex(currIndex);
                  }
              }
          }

          // Запоминаем текущую точку для следующей интерполяции
          lastDisplayX = displayX;
          lastDisplayY = displayY;
after_draw: ;
      } else {
          // Нет касания — сбрасываем предыдущую точку, чтобы не тянуть линию
          lastDisplayX = -1;
          lastDisplayY = -1;
      }

      // Обработка кнопок изменения частоты
      btn1Now = (uint8_t)HAL_GPIO_ReadPin(BUTTON1_GPIO_Port, BUTTON1_Pin);
      btn2Now = (uint8_t)HAL_GPIO_ReadPin(BUTTON2_GPIO_Port, BUTTON2_Pin);
      uint32_t nowMs = HAL_GetTick();

      // BUTTON1 (PC0) - уменьшение частоты на 1 кГц (нажата = 0, pull-up)
      // Детектируем фронт нажатия: было 1, стало 0
      if (btn1Now == 0 && prevButton1State == 1) {
          if (nowMs - lastButton1TickMs > 200U) { // debounce 200 мс
              lastButton1TickMs = nowMs;
              if (currentWaveFreqHz > MIN_FREQ_HZ) {
                  uint32_t newFreq = currentWaveFreqHz - FREQ_STEP_HZ;
                  if (newFreq < MIN_FREQ_HZ) newFreq = MIN_FREQ_HZ;
                  currentWaveFreqHz = newFreq;
                  SetWaveformFrequency(currentWaveFreqHz);
              }
          }
      }
      prevButton1State = btn1Now;

      // BUTTON2 (PC1) - увеличение частоты на 1 кГц (нажата = 0, pull-up)
      // Детектируем фронт нажатия: было 1, стало 0
      if (btn2Now == 0 && prevButton2State == 1) {
          if (nowMs - lastButton2TickMs > 200U) { // debounce 200 мс
              lastButton2TickMs = nowMs;
              if (currentWaveFreqHz < MAX_FREQ_HZ) {
                  uint32_t newFreq = currentWaveFreqHz + FREQ_STEP_HZ;
                  if (newFreq > MAX_FREQ_HZ) newFreq = MAX_FREQ_HZ;
                  currentWaveFreqHz = newFreq;
                  SetWaveformFrequency(currentWaveFreqHz);
              }
          }
      }
      prevButton2State = btn2Now;

      // Уменьшаем задержку для более частых выборок касаний
      HAL_Delay(1);
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 8;
  RCC_OscInitStruct.PLL.PLLN = 180;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 2;
  RCC_OscInitStruct.PLL.PLLR = 2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }
  /** Activate the Over-Drive mode
  */
  if (HAL_PWREx_EnableOverDrive() != HAL_OK)
  {
    Error_Handler();
  }
  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief DAC Initialization Function
  * @param None
  * @retval None
  */
static void MX_DAC_Init(void)
{

  /* USER CODE BEGIN DAC_Init 0 */

  /* USER CODE END DAC_Init 0 */

  DAC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN DAC_Init 1 */

  /* USER CODE END DAC_Init 1 */
  /** DAC Initialization
  */
  hdac.Instance = DAC;
  if (HAL_DAC_Init(&hdac) != HAL_OK)
  {
    Error_Handler();
  }
  /** DAC channel OUT1 config
  */
  sConfig.DAC_Trigger = DAC_TRIGGER_T8_TRGO;
  sConfig.DAC_OutputBuffer = DAC_OUTPUTBUFFER_ENABLE;
  if (HAL_DAC_ConfigChannel(&hdac, &sConfig, DAC_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN DAC_Init 2 */

  /* USER CODE END DAC_Init 2 */

}

/**
  * @brief SPI1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI1_Init(void)
{

  /* USER CODE BEGIN SPI1_Init 0 */

  /* USER CODE END SPI1_Init 0 */

  /* USER CODE BEGIN SPI1_Init 1 */

  /* USER CODE END SPI1_Init 1 */
  /* SPI1 parameter configuration*/
  hspi1.Instance = SPI1;
  hspi1.Init.Mode = SPI_MODE_MASTER;
  hspi1.Init.Direction = SPI_DIRECTION_2LINES;
  hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi1.Init.NSS = SPI_NSS_SOFT;
  hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4;
  hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi1.Init.CRCPolynomial = 10;
  if (HAL_SPI_Init(&hspi1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI1_Init 2 */

  /* USER CODE END SPI1_Init 2 */

}

/**
  * @brief TIM8 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM8_Init(void)
{

  /* USER CODE BEGIN TIM8_Init 0 */

  /* USER CODE END TIM8_Init 0 */

  TIM_SlaveConfigTypeDef sSlaveConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};

  /* USER CODE BEGIN TIM8_Init 1 */

  /* USER CODE END TIM8_Init 1 */
  htim8.Instance = TIM8;
  // Таймер запускает ЦАП частота триггера = Nточек * 1 кГц
  // TIM8 тактируется от APB2 Timer Clock (в данной конфигурации 180 МГц)
  htim8.Init.Prescaler = 0;
  htim8.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim8.Init.Period = (uint32_t)((180000000UL / (uint32_t)(DAC_DATA_SIZE * 1000UL)) - 1UL);
  htim8.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim8.Init.RepetitionCounter = 0;
  htim8.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim8) != HAL_OK)
  {
    Error_Handler();
  }
  sSlaveConfig.SlaveMode = TIM_SLAVEMODE_DISABLE;
  sSlaveConfig.InputTrigger = TIM_TS_ITR0;
  if (HAL_TIM_SlaveConfigSynchro(&htim8, &sSlaveConfig) != HAL_OK)
  {
    Error_Handler();
  }
  // Выдаём событие UPDATE на TRGO для триггера ЦАП
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_UPDATE;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim8, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM8_Init 2 */

  /* USER CODE END TIM8_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOB, TFT_CS_Pin|TFT_RST_Pin|TFT_DC_Pin, GPIO_PIN_RESET);
  // CS сенсора должен быть HIGH (неактивен) при инициализации
  HAL_GPIO_WritePin(TOUCH_CS_GPIO_Port, TOUCH_CS_Pin, GPIO_PIN_SET);

  /*Configure GPIO pins : TOUCH_CS_Pin TFT_CS_Pin TFT_RST_Pin TFT_DC_Pin */
  GPIO_InitStruct.Pin = TOUCH_CS_Pin|TFT_CS_Pin|TFT_RST_Pin|TFT_DC_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : BUTTON1_Pin BUTTON2_Pin */
  GPIO_InitStruct.Pin = BUTTON1_Pin|BUTTON2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */

