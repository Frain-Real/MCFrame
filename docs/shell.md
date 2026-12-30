# Shell over USB и TCP

## USB CDC

```cpp
usb::cdc::Acm acm;
usb::cdc::AcmConsole port(acm, usb_hal);
shell::Console console;
port.init(console);
// цикл: usb_hal.poll(); acm.on_out(...); port.poll();
```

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
`cfg.allow_dangerous = true`; фильтр `allow_peers` сравнивает адрес клиента
с подсетью по маске.
