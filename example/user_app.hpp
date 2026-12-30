// Интерфейс приложения: только ядро ОС через "os/...", без платформенных заголовков.
#pragma once

#include "os/common.hpp"
#include "os/core/task/sheduler.hpp"

/// Зарегистрировать задачи приложения; Ok, если все созданы.
embed::Status user_app_register(embed::scheduler& sched) noexcept;

/// Необязательный самотест (вызывается до запуска планировщика).
embed::Status user_app_selftest() noexcept;

/// Демонстрация драйвера АЦП.
embed::Status user_app_adc_demo() noexcept;

/// Демонстрация асинхронного ввода-вывода с линейным кодом.
embed::Status user_app_async_demo() noexcept;

/// Зарегистрировать участников сторожа (до Service::start()): участник — то,
/// что ОБЯЗАНО работать; сервис снимает кормление, если кто-то опоздал.
embed::Status user_app_watchdog_register() noexcept;

/// Отчёт сторожа: сроки, кормления, отказы и посмертная запись прошлой загрузки.
void user_app_report_watchdog() noexcept;

/// Предупреждение сторожа (Mode::Warning) из ПРЕРЫВАНИЯ ТИКА перед сбросом:
/// коротко, без блокировок/сна/шин — задача лишь отметить факт.
void user_app_watchdog_warning(void* arg) noexcept;

/// Отчёт о RAM: статические ёмкости ядра, куча, пулы и водяные знаки стеков.
/// Водяной знак — реальный пик: печатать ПОСЛЕ работы задач, чтобы видеть,
/// можно ли уменьшить стек.
void user_app_report_ram() noexcept;

/// Зарегистрировать задачу приёма прошивки (до sched.start()).
embed::Status user_app_ota_register(embed::scheduler& sched) noexcept;

/// Инициализация OTA: где лежит новая прошивка и по какому интерфейсу
/// принимается. До sched.start(); нужны время и сторож. Возврат: Ok | ошибка.
embed::Status user_app_ota_init() noexcept;

/// Отчёт OTA: интерфейс, слоты, принято/проверено/активировано, пробная загрузка.
void user_app_report_ota() noexcept;

/// Отчёт энергосбережения: загрузка CPU по окнам, простой и глубокий сон,
/// причины отказов. По измеренному пику выбирается СТАТИЧЕСКИЙ профиль частоты
/// (power::project_load_percent) — печатать после работы системы.
void user_app_report_power() noexcept;
