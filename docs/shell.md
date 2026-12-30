# Shell over USB и TCP

## USB CDC

```cpp
usb::cdc::Acm acm;
usb::cdc::AcmConsole port(acm, usb_hal);
shell::Console console;
port.init(console);
// цикл: usb_hal.poll(); acm.on_out(...); port.poll();
```

## Строка ввода

`Console::feed()` — построчный редактор: `\r` и `\n` равноправны, пара
`\r\n` завершает команду один раз. Поддерживаются Backspace/Delete,
стрелки влево/вправо, Home/End, история (до 4 команд, Up/Down), дополнение
команд по Tab (до первого пробела) и отмена строки по Ctrl+C. Ввод и
перерисовка эхом выводятся в терминал; для терминалов с локальным эхом
эхо можно выключить через `console.set_echo(false)`.

Строка ограничена 63 символами. При переполнении выводится
`line too long (max 63 chars), command discarded`, строка отбрасывается
целиком и не исполняется; после Enter консоль готова к новой команде.
История очищается при повторном `init()` и при подключении нового
TCP-клиента. Байты вне строки (`\0`, иные управляющие символы) игнорируются.

## Опасные команды

Команды с флагом `kCommandDangerous` не исполняются без явного
подтверждения `--yes`. Без него консоль печатает
`dangerous command requires --yes: <команда> --yes` и не вызывает обработчик;
в `help` такие команды помечены `[requires --yes]`. Например:

```text
> reboot
dangerous command requires --yes: reboot --yes
> reboot --yes
rebooting...
```

Тот же барьер действует для удалённой TCP-сессии: недостаточно
`cfg.allow_dangerous = true`, команду всё равно нужно подтвердить `--yes`.
Без `allow_dangerous` команда отклоняется раньше — как `denied`.
Включение TCP-shell остаётся явным opt-in приложения: сервер не создаётся
и не начинает слушать сам, `begin()` требует токен и адрес привязки, а
опасные команды по умолчанию запрещены.

Переключение образа OTA тоже опасное действие и требует подтверждения:
`ota activate <0|1> --yes` активирует проверенный слот (при подписанной
политике — только с проверенной подписью) и печатает, что нужна
перезагрузка; `ota rollback --yes` выбирает годный слот для отката.
Команда `ota status` (и `ota` без аргументов) показывает состояние сессии,
слоты, версии, признаки проверки и подписи, политику подписи и счётчики.
Команды записи flash/erase в этот shell не входят; если они появляются в
приложении, их достаточно пометить `kCommandDangerous` — подтверждение и
дистанционный запрет сработают автоматически.

## Диагностика

Заголовок `os/shell/shell_diag.hpp` добавляет команды `power` и `net status`:

```cpp
shell::Diagnostics diag{};
diag.net_status  = my_net_status;    // bool my_net_status(void*, shell::NetStatus&)
diag.rtc_source  = my_rtc_source;    // "LSE" / "LSI"; необязательно
diag.wake_reason = my_wake_reason;   // необязательно
shell::add_diagnostics_commands(console, diag);
```

`power` печатает состояние супервизора энергосбережения (профиль, частоту,
нагрузку, счётчики сна и отказов), backend RTC и источник его тактирования,
а также последнюю причину пробуждения/сброса. Если провайдер
`rtc_source`/`wake_reason` не задан, источник RTC помечается `unknown`, а
причина берётся из `watchdog::Service::reset_cause()` (`power-on`,
`software reset`, `independent watchdog`, `low-power wake` и т. п.).

`net status` печатает `link`, `iface`, `dhcp`, `address`, `gateway`, `dns` и
последнюю ошибку. Единого сетевого менеджера в ядре нет (DHCP, DNS, W5500,
RNDIS и lwIP настраиваются приложением), поэтому без провайдера команда
честно отвечает `no status provider configured`, а не выдумывает данные.
Провайдеры system-wide: последний вызов `set_diagnostics_provider()` /
`add_diagnostics_commands()` заменяет предыдущие.

Ошибки и таймауты в диагностике печатаются человекочитаемо и с числовым
кодом `Status`, например `last error: timeout (no response from device)
[code 4]`; `shell::status_text(Status)` даёт единый текст для остальных
команд приложения. Обработчик команды shell по-прежнему `void`, поэтому
код возврата самой команды не поддерживается — это ограничение API строки
ввода, а не диагностических команд.

## TCP

TCP-консоль — явный opt-in приложения и всегда с аутентификацией. `TcpServer`
не слушает все интерфейсы: адрес привязки обязателен.

```cpp
shell::Console console;
shell::TcpServer server(board::sockets(), console);

shell::TcpServer::Config cfg{};
cfg.port = 2323;
cfg.token = "replace-with-long-token";   // 8..64 печатных символа без пробелов
cfg.bind_interface = true;
cfg.bind_addr[0] = 192; cfg.bind_addr[1] = 168;
cfg.bind_addr[2] = 4;   cfg.bind_addr[3] = 1; // адрес AP или STA
// cfg.allow_dangerous = true;            // по умолчанию опасные команды запрещены
// cfg.allow_peers = true;                // дополнительный фильтр по подсети
// cfg.allow_addr[0] = 192; cfg.allow_addr[1] = 168;
// cfg.allow_addr[2] = 4;   cfg.allow_addr[3] = 0;
// cfg.allow_mask[0] = 255; cfg.allow_mask[1] = 255;
// cfg.allow_mask[2] = 255; cfg.allow_mask[3] = 0;

config::OsTimer::Start();                 // уже инициализированный таймер ОС
Status st = server.begin(cfg);            // InvalidArg / Unavailable / NotSupported
// цикл: server.poll();
```

`begin()` проверяет порт, токен, таймаут и число попыток, затем требует
запущенный таймер ОС (`OsTimer`) и сокет с `listen_on` для привязки. Если
платформа не умеет `listen_on` (сейчас W5500 и RNDIS), сервер не открывается —
это осознанный fail-closed. Для уже установленного сокета есть
`shell::TcpConsole`: `port.attach(sock, console)` по умолчанию тоже запрещает
команды с `kCommandDangerous`; разрешить их можно только явно вторым
аргументом `attach(..., true)`.

После подключения сервер пишет `Token:`. Ввод токена не эхоируется, строка
ограничена 64 символами; при ошибке даётся ещё попытка (по умолчанию 3,
максимум 10), после исчерпания попыток или таймаута (по умолчанию 30 с)
соединение закрывается, а слушатель сразу готов к новому клиенту. До
успешной аутентификации команды не исполняются. При успехе консоль получает
копию таблиц команд шаблона, после чего работает обычная строка ввода.
Опасные команды (например, `reboot`) выполняются только при
`cfg.allow_dangerous = true` и явном `--yes` в аргументах; фильтр
`allow_peers` сравнивает адрес клиента с подсетью по маске.
