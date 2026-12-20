////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ПРОСТАЯ ВЕРСИЯ ЗАМКА //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Библиотеки ------------------------------------------------------------------------------------------------------------------------------------------------------
#include "LockSimpleSettings.h"							// Конфигурируемые настройки
#include <SimpleSerialPrint.h>							// Вывод в serial от Ереси
#include <CyberwallMySQL.h>								// Методы для работы со стражной MySQL базой от Ереси
#include <CyberwallRFID.h>								// Методы для работы с RFID от Ереси
#include "TonTimer.h"									// TON timer
#include <buildTime.h>									// Дата время компиляции
#include <Preferences.h>								// Энергонезависимая память EEPROM Preferences (NVS)
#include <esp_task_wdt.h>								// Вотчдог
#include <WiFi.h>										// WiFi
#include <CyberwallBuzzer.h>							// Последовательности звуковых сигналов зуммера от Ереси

// Глобальные переменные -------------------------------------------------------------------------------------------------------------------------------------------

WiFiClient wifiClient;									// Встроенный WiFi
CyberwallMySQL mysql(									// Cyberwall БД
	wifiClient,
	MYSQL_SERVER_IP,
	MYSQL_SERVER_PORT,
	MYSQL_USER,
	MYSQL_PASSW,
	MYSQL_DB_CONFIG,
	MYSQL_RECONNECT_INTERVAL
);
CyberwallRFID rfid(										// RFID
	RFID_PIN_SS,
	RFID_PIN_RST,
	RFID_CARD_ID_BLOCK_NO,
	RFID_SECUR_BLOCK_NO,
	RFID_KEY_A,
	RFID_REREADING_TIMEOUT,
	RFID_READ_RETRY_TIMEOUT,
	RFID_MAX_READ_RETRIES
);
Preferences 	preferences;							// Объект для работы с энергонезависимой памятью
CyberwallBuzzer buzzer(BUZZER_PIN);						// Зуммер

uint32_t 		lockId 		= 0;						// ID замка (в БД lock_id), 0 если не задан, нормальные значения от LOCK_ID_MIN до LOCK_ID_MAX (оба значения включительно)
bool			openState 	= false;					// Замок сейчас открыт

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ФУНКЦИИ //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
void setup() {
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

	// Serial -------------------------------------------------------------------------------------------------------------------------------------------------------
	Serial.begin(115200);

	// Светодиоды ---------------------------------------------------------------------------------------------------------------------------------------------------
	pinMode(LED_PIN_ERROR, OUTPUT);								// Режим выхода
	pinMode(LED_PIN_GREEN, OUTPUT);
	pinMode(LED_PIN_RED, OUTPUT);
	gpio_set_drive_capability(									// Максимальный drive strength для максимального тока без просадки напряжения на зеленом и красном
		static_cast<gpio_num_t>(LED_PIN_GREEN),
		GPIO_DRIVE_CAP_3
	);
	gpio_set_drive_capability(									// Максимальный drive strength для максимального тока без просадки напряжения на зеленом и красном
		static_cast<gpio_num_t>(LED_PIN_RED),
		GPIO_DRIVE_CAP_3
	);
	digitalWrite(LED_PIN_ERROR, false);							// Вкл зеленый и красный - инициализация началась
	digitalWrite(LED_PIN_GREEN, true);
	digitalWrite(LED_PIN_RED, true);

	// Приветствие пользователю в Serial
	#pragma region Hello
	ENTER;
	PRINTL("//////////////////////////////////////////////////////////////////////////////");
	PRINTL("Замок (простой) на ПРИ Cyberpunk.");
	PRINTL("(с) МГ НОЧНАЯ СТРАЖА и ДМИТРИЙ *ЕРЕСЬ* ЕРИСОВ, 2026-2027гг.");
	ESP32_MYSQL_DISPLAY1("\nЗапуск устройства на плате: ", ARDUINO_BOARD);
	PRINT("Дата компиляции: ");
	PRINT(BUILD_YEAR);
	PRINT(".");
	PRINT(BUILD_MONTH);
	PRINT(".");
	PRINT(BUILD_DAY);
	PRINT(" ");
	PRINT(BUILD_HOUR);
	PRINT(":");
	PRINT(BUILD_MIN);
	PRINT(":");
	PRINTL(BUILD_SEC);
	ENTER;
	#pragma endregion

	// Вотчдог -----------------------------------------------------------------------------------------------------------------------------------------------------
	// Инициализация по умолчанию выполняется автоматически ESP-IDF, время по умолчанию CONFIG_ESP_TASK_WDT_TIMEOUT_S = 5 секунд
	// Также контроллируется IDLE0, IDLE1 нет
	esp_task_wdt_config_t wdtConfig = {
		.timeout_ms = 10000,				// Время в мс (по умолчанию 5 сек)
		.idle_core_mask = 1 << 0,			// Перезагрузка если ядро 0 долго не было в IDLE (так сделано по умолчанию)
		.trigger_panic = true				// При срабатывании выполнить panic handle
	};
	esp_task_wdt_reconfigure(&wdtConfig);	// Переконфигурировать wdt
	enableLoopWDT();	// Добавить к контролю setup и loop (в задаче taskLoop), также включает автоматический сброс вотчдог каждый цикл

	// Чтение из EEPROM ID замка
	preferences.begin("lockPref", false);						// Открыть область памяти lockPref на чтение и запись
	lockId = preferences.getUInt("lockId");						// Прочитать ID замка, если его там нет вернет 0
	if (lockId < LOCK_ID_MIN || lockId > LOCK_ID_MAX) {
		log_e("Некорректный ID замка при чтении из памяти: %u. Сброшен на 0.", lockId);
		PRINT("Некорректный ID замка сброшен. ID должен быть от ");
		PRINT(LOCK_ID_MIN);
		PRINT(" до ");
		PRINT(LOCK_ID_MAX);
		PRINTL2(", а был: ", lockId);
		lockId = 0;
		preferences.putInt("lockId", lockId);
	}
	if (!lockId) {
		// Нулевое значение
		PRINT("======= ID ЗАМКА НЕ ЗАДАН! Отправь число от ");
		PRINT(LOCK_ID_MIN);
		PRINT(" до ");
		PRINT(LOCK_ID_MAX);
		PRINTL(" в терминал для установки. =======");
	}
	else {
		// Корректное значение
		log_i("ID замка: %u", lockId);
		PRINTL2("ID замка: ", lockId);
	}
	preferences.end();											// Энергонезависимая память - завершение работы

	// SPI для RFID -------------------------------------------------------------------------------------------------------------------------------------------------
	// Распиновка SPI стандартная для ESP32C3 Dev Module но нестандартная для AirM2M_CORE_ESP32C3!
	if (SPI.begin(4,5,6,7)) {
		log_d("Инициализация SPI для RC522 завершена.")
	}
	else {
		log_e("Ошибка инициализации SPI для RC522. Запуск остановлен, ожидание перезагрузки по watchdog.")
		while (true) delay(1000);
	}

	// RFID ---------------------------------------------------------------------------------------------------------------------------------------------------------
	rfid.init();

	// Зуммер -------------------------------------------------------------------------------------------------------------------------------------------------------
	buzzer.init();

	// WiFi ---------------------------------------------------------------------------------------------------------------------------------------------------------
	String _hostmane = String(WIFI_HOSTNAME)+"-"+String(lockId);// Имя устройства в сети, например LockSimple-12987
	WiFi.setHostname(_hostmane.c_str());						// Задать имя устройства в сети
	WiFi.onEvent(wifiEvent);									// Назначение обработчика для событий WiFi
	PRINT("Подключение WiFi к ");
	PRINT(WIFI_SSID);
	WiFi.begin(WIFI_SSID, WIFI_PASSW);
	while (WiFi.status() != WL_CONNECTED) {
		delay(500);
		PRINT(".");
	}
	ESP32_MYSQL_DISPLAY1(" Подключено к WiFi. IP:", WiFi.localIP());
	buzzer.play(BUZZER_SUCCESS_MAJOR);
	log_i("======= Запуск завершен =======");
	PRINTL("======= Запуск завершен =======");
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
void loop() {
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

	// Обработка переферии =========================================================================================================================================

	mysql.processing(WiFi.status() == WL_CONNECTED);		// Открыть и поддерживать соединение с БД
	bool _linkOk = (WiFi.status() == WL_CONNECTED) && mysql.isConnected();
	rfid.processing();										// RFID считыватель
	buzzer.processing();									// Зуммер

	// Светодиод связи - не горит когда нет WiFi, мигает если есть WiFi но нет БД, горит когда связь есть
	if (_linkOk) {
		digitalWrite(LED_PIN_ERROR, true);
	}
	else {
		if (WiFi.status() == WL_CONNECTED) {
			// WiFi есть, БД нет - мигание
			static bool blueLedOn = true;
			uint32_t _now = millis();
			static uint32_t blueLedLastSwitchTime = _now;
			if (_now - blueLedLastSwitchTime >= LED_BLUE_FLASH_PERIOD) {
				blueLedOn = !blueLedOn;
				blueLedLastSwitchTime = _now;
			}
			digitalWrite(LED_PIN_ERROR, blueLedOn);
		}
		else {
			// Нет WiFi
			digitalWrite(LED_PIN_ERROR, false);
		}
	}

	// Сообщения в терминал и звуки при пропаже и появлении связи =================================================================================================

	static bool prevLinkOk = false;
	if (!_linkOk && prevLinkOk) {
		// Исчезновение связи
		PRINTL4("Нет связи. WiFi.status = ", WiFi.status(), ", mysqlIsConnected = ", mysql.isConnected());
		buzzer.play(BUZZER_ERROR_MAJOR);
	}
	if (_linkOk && !prevLinkOk) {
		// Появление связи
		PRINTL4("Восстановление связи. WiFi.status = ", WiFi.status(), ", mysqlIsConnected = ", mysql.isConnected());
		buzzer.play(BUZZER_SUCCESS_MAJOR);
	}
	prevLinkOk = _linkOk;

	// Главный алгоритм работы замка ===============================================================================================================================

	if (_linkOk) {
		// Есть связь

		// Работа замка от прикладывания карты
		uint64_t _cardId = 0;
		CyberwallRFID::Error _rfidError = CyberwallRFID::Error::NO_ERROR;
		if (rfid.isNewAvailable(_rfidError, _cardId)) {
			// Считана новая метка
			if (_rfidError == CyberwallRFID::Error::OTHER) {
				// Не специфическая ошибка при чтении
				buzzer.play(BUZZER_ERROR_MINOR);
				PRINTL("Ошибка чтения карты OTHER.");
			}
			else if (_rfidError == CyberwallRFID::Error::CARD_ID_EMPTY) {
				// Считана карта с cardId = 0
				buzzer.play(BUZZER_ERROR_MINOR);
				PRINTL("Прочитана карта с card_id = 0.");
			}
			else {
				// Успешное чтение
				PRINTL2("Успешное чтение карты, cardId: ", _cardId);
				// Запрос к БД - проверка права доступа к замку
				bool _accessGranted = false;
				CyberwallMySQL::Error _mysqlError = mysql.checkLockAccess(lockId, _cardId, _accessGranted);
				CyberwallMySQL::printErrCode(_mysqlError);
				switch (_mysqlError) {
				case CyberwallMySQL::Error::NO_ERROR:
					// Успешный запрос
					if (_accessGranted) {
						// Доступ разрешен
						buzzer.play(BUZZER_SUCCESS_MAJOR);
						openState = true;
					}
					else {
						// Доступ запрещен
						buzzer.play(BUZZER_ERROR_MAJOR);
						openState = false;
					}
					break;
				case CyberwallMySQL::Error::USER_NOT_FOUND:
					// Пользователь не найден в БД
					buzzer.play(BUZZER_ERROR_MINOR);
					break;
				default:
					// Любая другая ошибка
					buzzer.play(BUZZER_ERROR_MINOR);
					break;
				}
			}
		}

		// Дистанционное открытие замка
		//////////////// проверять по cyberwall.locks.lock_id поле cyberwall.locks.open_cmd

	}

	// Сброс открытого состояния по таймеру
	static TonTimer openStateResetTimer;
	openStateResetTimer.Parameters(openState, OPEN_STATE_TIMEOUT, TimeFormat::Seconds);
	if (openStateResetTimer.Q()) {
		openState = false;
	}

	// Светодиоды состояния замка откр/закр
	if (openState) {
		digitalWrite(LED_PIN_GREEN, true);
		digitalWrite(LED_PIN_RED, false);
	}
	else {
		digitalWrite(LED_PIN_GREEN, false);
		digitalWrite(LED_PIN_RED, true);
	}
		

	// Serial ======================================================================================================================================================

	// Изменение ID замка
	if (Serial.available()) {
		// Получена строка в терминале
		int64_t _value = Serial.readStringUntil('\n').toInt();
		if (_value >= LOCK_ID_MIN && _value <= LOCK_ID_MAX) {
			// Корректный ID
			lockId = (uint32_t)(_value);
			preferences.begin("lockPref", false);
			preferences.putUInt(lockId);
			preferences.end();
			PRINTL2("ID замка изменен и записан: ", lockId);
		}
		else {
			PRINT("Некорректный ID замка. ID должен быть от ");
			PRINT(LOCK_ID_MIN);
			PRINT(" до ");
			PRINT(LOCK_ID_MAX);
			PRINTL2(", а ввод обработан как: ", _value);
		}
	}

	// WiFi ========================================================================================================================================================

	// Переподключение WiFi при проблемах связи
	static bool wifiReconnecting = false;
	static TonTimer wifiReconnectTimer;
	if (WiFi.status() == WL_CONNECTED && wifiReconnecting) {
		// Успешно переподключился
		wifiReconnecting = false;
		PRINTL("Успешное подключение к WiFi.");
	}
	if (wifiReconnectTimer.Q() && wifiReconnecting) {
		// Таймаут попытки соединения
		wifiReconnecting = false;
		PRINTL("Не удалось подключится к WiFi.");
	}
	wifiReconnectTimer.Parameters(wifiReconnecting,5.0,TimeFormat::Seconds);
	
	// Проверка WiFi
	if (WiFi.status() != WL_CONNECTED) {
		// WiFi не подключен
		if (!wifiReconnecting) {
			// Отсутствие подключения только что обнаружено - начать переподключение
			PRINTL3("WiFi не подключен. WiFi status = ",WiFi.status(),". Переподключение...");
			WiFi.reconnect();
			wifiReconnecting = true;
		}
	}

}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ОБРАБОТЧИК СОБЫТИЙ WIFI //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void wifiEvent(WiFiEvent_t event, WiFiEventInfo_t info)
{
    switch (event)
    {
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
           	PRINTL2("WiFi Event: отключен. reason = ", info.wifi_sta_disconnected.reason);
            //WiFi.reconnect();
            break;
		case ARDUINO_EVENT_WIFI_STA_GOT_IP:
            PRINTL2("WiFi Event: подключен. IP: ", WiFi.localIP());
            break;
		default:
			PRINTL2("WiFi Event: ",event);
			break;
    }
}