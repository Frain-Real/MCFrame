# MCFrame API

Практический справочник по публичному API MCFrame. Источник истины — заголовки в `src/os/`, `src/hal/`, `src/boards/` и `CMakeLists.txt`; здесь собраны основные типы, контракты, владение и ограничения. Почти всё живёт в пространстве имён `embed` (исключения: фасад `board::`, `embed::kernel`, `embed::net`, `embed::nvs`, `embed::ota`, `embed::boot`, `embed::fs`, `embed::shell`, `embed::usb`, `embed::rtc`, `embed::power`, `embed::watchdog`, `embed::log`, `embed::hal`, `embed::rust`).

Общие правила: C++17 без исключений и RTTI; методы помечены `noexcept`; ошибка возвращается `Status` (или `false`/`nullptr` там, где это указано); буферы, стеки и объекты ядра статические; внутри ISR нельзя блокироваться, выделять память и брать обычные блокировки.

## <a id="common"></a>Общие типы и Status

Заголовок: `src/os/common.hpp`.

```cpp
#include "os/common.hpp"
using namespace embed;
```

`Status` — единственный код ошибки:

`Ok`, `InvalidArg`, `NoMemory`, `Busy`, `Timeout`, `NotFound`, `AlreadyExists`, `PermissionDenied`, `NotSupported`, `HardwareError`, `Unavailable`, `Fault`, `Aborted`, `TimeNotSynced`, `Overflow`, `Corruption`.

Контракты:
- `InvalidArg` — null/неверный аргумент; `Timeout` — истёк срок ожидания (для ожидающих вызовов `ticks == 0`/`timeout_ms == 0` означает «бесконечно» там, где это документировано); `NotSupported` — операция не реализована транспортом/платформой; `NotFound` — ключ/объект/узел; `NoMemory` — нет места в статическом пуле/буфере; `Busy` — занято/повторный вход; `Unavailable` — сервис не готов/соединение закрыто.
- Таймауты ожидания задаются в тиках ядра (`uint32_t ticks`); `0` у блокирующих вызовов обычно означает «ждать бесконечно», у сетевых `timeout_ms` — наоборот, «один неблокирующий опрос» (см. каждый API).
- `using Timeout = uint64_t; constexpr Timeout WaitForever = ~Timeout{0};` и `kNoDeadline = 0xFFFFFFFFu` — для абсолютных дедлайнов.
- `Handle`, `ThreadId`, `ProcessId`, `IrqNumber`, `Milliseconds`, `Microseconds` — базовые алиасы.

`Lock` — короткая критическая секция, запрещающая прерывания/переключение:

```cpp
Lock l;
// ... атомарное изменение состояния ...
l.unlock_early();   // досрочно
```

Не вызывайте внутри `Lock` блокирующие API. `atomic_t<T>` (`load()`, `store()`, `fetch_add()`) — для данных, которые пишет ISR и читает задача; для составных структур используйте `Lock`.

## <a id="kernel"></a>Ядро, задачи, планировщик

Заголовки: `src/os/core/task/task.hpp`, `src/os/core/task/sheduler.hpp` (имя файла именно с опечаткой), фасад `src/os/kernel/kernel_api.hpp`. Ёмкости: `config::kMaxCores` (`MCFRAME_MAX_CORES`, только 1 — SMP не поддерживается), `config::kMaxPriority` (`MCFRAME_MAX_PRIORITIES`, по умолчанию 8), `task::kMaxTasks = 32`. Учёт менеджера памяти ограничен `MCFRAME_MAX_TASKS` (по умолчанию 8; не больше `kMaxTasks`).

**SMP не поддерживается.** `MCFRAME_MAX_CORES` допускает только 1: CMake завершает конфигурацию ошибкой при другом значении, а `src/os/config/os_config.hpp` дополнительно проверяет это `static_assert` (для прямой компиляции с `-DMCFRAME_MAX_CORES=2`). Параметры `core`/`core_id` (включая `kAnyCore`), `core_count()`, `CurrentCore` и IPI-хуки платформы (`platform::Ops`) остаются в публичном API для будущего SMP, но одноядерная сборка использует только ядро 0.

Задача:

```cpp
embed::task t;
Status st = t.init(entry, ctx, "name", stack_words, priority,
                   embed::task_type::static_task, embed::kAnyCore);
```

- `entry` — `void (*)(void*)`, `ctx` — аргумент; `stack_words` — размер стека в 32-битных словах; `priority` по умолчанию 0, значения `>= kMaxPriority` прижимаются к `kMaxPriority - 1`; **меньшее число — выше приоритет** (idle-задача создаётся с `kMaxPriority - 1`). `task_type` — `static_task`/`dynamic_task`; `core` — `kAnyCore` или номер ядра (в текущей одноядерной сборке используется только ядро 0).
- Повторный `init()` активной задачи возвращает `Busy`. Задача обязана жить дольше записи в планировщике.
- Задача встаёт в готовые только после `scheduler::instance().add_task(&t, stack, stack_words, core_id)`; эта функция возвращает `false`, если нет места/неверные аргументы. Стек можно взять из `memory_manager::stack_alloc()` или статический массив; планировщик владеет записью задачи, но не стеком.

Планировщик — синглтон `embed::scheduler::instance()`:

| Метод | Назначение |
|---|---|
| `init()` | создать idle-задачу; требует инициализированного менеджера памяти (`Status`) |
| `start()` | запустить планировщик, не возвращается |
| `add_task(t, stack, stack_words, core_id = kAnyCore)` | поставить задачу (`bool`); `core_id` допустим для API будущего SMP, сейчас выполняется только на core 0 |
| `remove_task(t)` | снять задачу; текущая задача получает управление обратно (`Status`) |
| `yield()` | добровольно отдать процессор |
| `sleep()` / `sleep_for(uint32_t ticks)` / `sleep_for_ms(uint32_t ms)` / `sleep_until_ms(uint64_t)` | сон на тик(и)/до дедлайна; `sleep()` — до явного пробуждения |
| `wakeup(t, core_id)` | разбудить задачу |
| `set_priority(t, p)` / `set_effective_priority(t, p)` | сменить приоритет |
| `block_on(obj, ticks)` / `unblock_one(obj)` / `block_on_locked(...)` | примитивы для примитивов синхронизации; прикладному коду обычно не нужны |
| `started()`, `core_count()`, `tick_ms()`, `static_bytes()` | состояние/диагностика (`core_count()` сейчас всегда 1) |

`task` предоставляет состояния `task_state` (`idle`, `ready`, `running`, `sleeping`, `blocked`, `done`), `start()`/`suspend()`/`resume()`, `sleep_for(ticks)`, `wake_from_sleep()`, `block_on(obj, ticks)`, `is_*()`; `wait_queue` — очередь ожидания для пользовательских примитивов.

Фасад `embed::kernel` (`src/os/kernel/kernel_api.hpp`) даёт короткие имена: `kernel::current()`, `kernel::ticks()`, `kernel::sleep_for(ticks)`, алиасы `kernel::task`, `kernel::scheduler`, `kernel::mutex`, `kernel::semaphore`, `kernel::event_flags`, `kernel::message_queue`, `kernel::mailbox`, `kernel::wait_queue`.

Время сна считается в тиках; длительность тика задаёт `config::OsTimer` (обычно 1 мс). Задачи ядра не выделяют память: все объекты и стеки статические.

## <a id="time"></a>Время, таймеры, отложенные callback'и

Заголовки: `src/os/time/timer.hpp`, `src/os/time/deferred_timer.hpp`, `src/os/time/duration.hpp`, `src/os/time/rtc.hpp`, конфигурация — `src/os/config/time_config.hpp`, `src/os/config/os_config.hpp`.

Основной таймер — алиас `embed::config::OsTimer`:

```cpp
using OsTimer = TimerModule<MCFRAME_TIMER_COUNT, MCFRAME_ALARM_COUNT, MCFRAME_HOOK_COUNT>;
```

По умолчанию 4 таймера, 2 будильника и 3 системных хука; число экземпляров задаётся макросами. Все методы статические.

`TimerModule::Config` (передаётся в `Init(const Config&)`):

| Поле | По умолчанию | Смысл |
|---|---|---|
| `min_tick_ms` | 1 | минимальный период аппаратного тика |
| `max_tick_ms` | 1000 | максимальный период |
| `default_tick_ms` | 10 | тик, когда нет активных таймеров/будильников |
| `alarm_tick_ms` | 1000 | проверка календарных будильников |
| `max_catchup` | 3 | максимум догоняющих вызовов периодического таймера за тик |
| `start_time_valid` | false | считать календарное время валидным сразу (тесты) |

Жизненный цикл: `Init(cfg)` → `Start()`, в ISR тика — `TickIsr()`/`SystemTick()`; `Stop()`. `TickIsr`/`SystemTick` должны вызываться платформенным обработчиком; `SetCallbackNotifier`/`RunPendingCallbacks` позволяют вынести пользовательские callback'и из критической секции (hook-механизм платформы).

Таймеры:

```cpp
config::OsTimer::TimerHandle h{};
Status st = config::OsTimer::CreateTimer(500, true, on_tick, arg, h);
config::OsTimer::StartTimer(h);
config::OsTimer::StopTimer(h);
config::OsTimer::SetTimerPeriod(h, 1000);
config::OsTimer::RemoveTimer(h);
```

`CreateTimer(period_ms, periodic, Callback_h cb, void* arg, TimerHandle& out)`; callback вызывается в контексте тика (ISR), поэтому должен быть коротким и неблокирующим. Пропущенные срабатывания догоняются не более `max_catchup` раз. Для работы в задаче используйте отложенный таймер.

`SetAlarm(const DateTime& when, Repeat repeat, Callback_h cb, void* arg, AlarmHandle& out)`, `CancelAlarm(AlarmHandle)`. Календарное время: `SyncTime(uint64_t epoch_sec, uint32_t ms = 0)`, `AdjustTimeMs(int32_t)`, `TimeValid()`, `TimeAvailable()`, `NowEpochSeconds()`, `NowEpochMs()`, `NowDateTime()`, `NowMs()`. `TimeValid()` — календарь синхронизирован; `TimeAvailable()` — доступен ли источник календарного времени (без него будильники не работают). `NowMs()` — монотонное время с момента старта. `TickMs()`, `NextDeadlineMs()`, `AdvanceMs()` — для платформенного тика/сна.

Отложенные callback'и — `embed::DeferredTimer<N>` (`src/os/time/deferred_timer.hpp`):

```cpp
static embed::WorkQueue<4> queue;
static uint32_t queue_stack[128];
queue.start("wq", queue_stack, 128, 5);

embed::DeferredTimer<4> timer;
timer.create(queue, 1000, true, on_timer_work, nullptr);  // callback в задаче wq
timer.start();
// ...
timer.stop();
timer.remove();
```

- `create(WorkQueue<N>& wq, uint32_t period_ms, bool periodic, Callback_h cb, void* arg = nullptr)` → `Status` (`AlreadyExists` при повторе, `InvalidArg` при null callback). `start()`/`stop()`/`remove()` возвращают `Status`; `created()` — создан ли; `dropped()` — сколько срабатываний не попало в очередь (очередь была полна).
- Callback таймера выполняется в ISR и лишь кладёт работу в очередь через `post_from_isr`; пользовательский callback исполняется в задаче-исполнителе очереди. `WorkQueue` и `DeferredTimer` должны пережить все поставленные работы; перед разрушением остановите таймер и дождитесь опустошения очереди. `remove()` не вычерпывает уже поставленные работы.
- Это правильный способ делать из таймера тяжёлую работу (логирование, сеть, FS): ISR не блокируется, потери видны в `dropped()`.

RTC и настенное время — `embed::rtc` (`src/os/time/rtc.hpp`):

- `rtc::Backend` — интерфейс `read(uint64_t& epoch_sec)` / `write(uint64_t epoch_sec)`; `rtc::SoftBackend` — программный (в RAM, с `invalidate()`/`valid()`).
- `rtc::WallClock`: `attach(Backend*)`, `attached()`, `init()`, `sync_from_rtc()`, `persist()`, `set_epoch(uint64_t)`, `epoch()`, `set_ppm(int16_t)`. `init()` читает время из backend; `persist()` пишет текущее время ОС в backend; `sync_from_rtc()` — обратное направление после глубокого сна/сброса. Привязка backend'а платформы: STM32F1 — `stm32::rtc::backend()` (BKP + счётчик секунд), F4/G4 — `stm32f4g4::rtc::backend()` (RTC TR/DR + BKP0R); на C3/платформе — соответствующий backend.
- Порядок инициализации: `power::Supervisor::instance().init(...)` → `config::OsTimer::Init(...)` → `WallClock::attach(...)`/`init()` → `config::OsTimer::Start()`. RTC на STM32 ленивый: выбирается LSE с откатом на LSI; F1 хранит секунды 1970–2106, F4/G4 — дату 2000–2099. Без синхронизации `TimeAvailable()`/`TimeValid()` дают `false`, `SyncTime` — `TimeNotSynced` по контракту календаря.

`embed::chrono` (`duration.hpp`) — `Duration`/`TimePoint` для `scheduler::sleep_for(Duration)`; единицы времени задаются явно.

## <a id="sync"></a>Синхронизация и IPC

Заголовки: `src/os/core/primitives/mutex.hpp`, `.../semaphore.hpp`, `src/os/core/ipc/{event_flags,message_queue,mailbox}.hpp`, `src/os/core/work/work_queue.hpp`. Все объекты статические, конструкторы `noexcept`, копирование запрещено.

### Mutex

```cpp
embed::mutex m;                       // не рекурсивный
embed::mutex rm(true);                // рекурсивный
embed::mutex cm(false, 10);           // потолок приоритета
Status st = m.lock(100);              // ticks; 0 — ждать бесконечно
m.unlock();
```

`explicit mutex(bool recursive = false, uint32_t ceiling = kNoCeiling)`. `lock(ticks = 0)` → `Ok`/`Timeout`; `try_lock()`; `unlock()` (только владелец); `owner()`, `locked()`. Реализованы priority inheritance и потолок приоритета; `kNoCeiling` отключает потолок. `lock_guard<M>` (`m` должен иметь `lock()`/`try_lock()`) удерживает блокировку в области видимости; `owns()` показывает, удалось ли захватить. Не блокируйтесь под блокировкой дольше необходимого; из ISR mutex не захватывают.

### Семафор

```cpp
embed::semaphore<embed::sem_type::counting, 4> sem;
sem.signal();            // из задачи
sem.signal_from_isr();   // из ISR
Status st = sem.wait(0); // 0 — бесконечно
```

`template <sem_type Type, uint32_t MaxCount = 1>`, `sem_type::{binary, counting}`; `wait(ticks = 0)` → `Ok`/`Timeout`; `try_wait()`; `signal()`; `signal_from_isr()`; `value()`. Пробуждённый ожидающий получает ресурс напрямую; потерянных пробуждений нет. Для binary `MaxCount == 1`.

### Очереди сообщений

`MessageQueue<T, N>`: `push(const T&, uint32_t ticks = 0)` → `Status`; `pop(T&, uint32_t ticks = 0)` → `Status`; `try_push`/`try_pop` → `bool`; `push_from_isr`/`pop_from_isr` → `bool` (не блокируются); `size()`, `empty()`, `full()`, `capacity()`. T обязан быть default-constructible; элемент создаётся placement new при push и разрушается при pop. Очередь фиксированной ёмкости, без динамической памяти.

`Mailbox<T>`: `post(const T&)` и `post_from_isr` **не блокируются и перезаписывают** значение; `pend(T&, ticks = 0)` → `Status`; `try_pend`; `peek`; `clear()`; `has_value()`. В отличие от `MessageQueue<T, 1>` не переполняется и не заставляет отправителя ждать.

### Event flags

```cpp
embed::EventFlags ev;
Status st = ev.wait(0x03, true, true, 1000); // ждать ALL, снять биты, таймаут 1000 тиков
ev.set(0x01);
ev.set_from_isr(0x02);
```

`wait(uint32_t mask, bool wait_all = false, bool clear_on_exit = true, uint32_t ticks = 0)`; `mask == 0` → `InvalidArg`, `ticks == 0` — бесконечно; `set`, `set_from_isr`, `clear`, `value`, `any`, `all`.

### Асинхронное ожидание (Completion)

`embed::async::completion` (`src/os/async/async_completion.hpp`) — одноразовое ожидание завершения ISR/DMA. `reset(WaitPolicy::Forever|Timeout, timeout_ms = 0, cb = nullptr, arg = nullptr)`, `begin()`, `post(const Completion&)` / `post_ok()` / `post_error()` (безопасно из ISR; `false`, если уже завершено), `done()`, `poll()`, `wait_status()`, `wait()`, `result()`, `status()`, `transferred()`, `elapsed_ms()`, `set_callback()`, `set_poll()`. `wait_status()` возвращает результат операции, `Timeout` при локальном таймауте или `Unavailable` без контекста задачи; `wait()` — `true` только при завершении операции (не при локальном таймауте). Локальный таймаут публикует `Status::Timeout` и не оставляет отложенного пробуждения; после завершения поздний `post()` отвергается.

### Work queue

`embed::WorkQueue<N>` (`src/os/core/work/work_queue.hpp`):

```cpp
embed::WorkQueue<8> wq;
static uint32_t wq_stack[256];
Status st = wq.start("wq", wq_stack, 256, 5);
wq.post(&do_work, ctx);        // из задачи, false — очередь полна
wq.post_from_isr(&do_work, ctx);
```

- `start(const char* name, uint32_t* stack, Size stack_words, uint32_t priority = 5)` — создать задачу-исполнитель; `AlreadyExists` при повторе, `InvalidArg` при null-стеке. Стек должен жить дольше очереди.
- `post(Fn, void* ctx = nullptr)` и `post_from_isr` — `Fn = void (*)(void*)`; `false`, если очередь заполнена. Работы исполняются FIFO в задаче-исполнителе; при пустой очереди задача спит. Пробуждение не теряется (исправлена гонка `post`/`sleep`). `size()`, `empty()`, `full()`, `started()` — диагностика.
- `post_from_isr` безопасен из прерывания; `post` из задачи.

Правила: из ISR — только `*_from_isr`, `signal_from_isr`, `set_from_isr`; никаких mutex/блокирующих вызовов. `Lock` — только для коротких участков.

## <a id="memory"></a>Память

Заголовок: `src/os/core/memory/memory_manager.hpp`. Глобальный экземпляр — `embed::g_memory_manager`, тип `embed::memory_manager`.

```cpp
Status st = embed::g_memory_manager.init(heap_bytes, stack_pool_words,
                                         ext_ram_words, ext_rom_bytes);
```

`init(Size heap_bytes, Size stack_pool_words, Size ext_ram_words = 0, Size ext_rom_bytes = 0)` — разметить статические регионы. Регионы задаёт линкер/платформа. `heap_bytes == 0` или пул 0 — соответствующий аллокатор не поднимается (`heap_available()` = false). `is_initialized()`.

- `heap_alloc(Size bytes)` → `void*` (nullptr при нехватке/выключенной куче); `heap_free(void*)`; `heap_usable_size(ptr)`; `heap_check()` — проверка целостности (испорченные/двойные free); `heap_faults()` — счётчик обнаруженных ошибок; `heap_total()`, `heap_free_bytes()`, `heap_used()`, `heap_largest_free()`.
- `stack_alloc(Size words)` → `uint32_t*`; `stack_free(uint32_t*)`; пул стеков — **LIFO**: освобождать можно только вершину (иначе `Status` ошибки). `task_stack_init(TaskHandler t, uint32_t* stack, Size words)` привязывает учёт стека к задаче; `task_stack_free(t)` — сколько слов свободно (watermark), `stack_free(stack)` — вернуть регион. `stack_pool_total()/used()/free()`, `tracked_count()`, `static_bytes()`.
- Память под объекты ядра не выделяется: задачи, очереди, таймеры, NVS, OTA — статические объекты приложения. `scheduler::init()` требует готового менеджера памяти (иначе нет стека idle).
- `MCFRAME_OVERRIDE_GLOBAL_ALLOCATOR=ON` подменяет глобальные `new`/`delete` на статическую кучу (для C++-объектов с конструкторами); сочетайте с `MCFRAME_SANITIZE=OFF` — ASan несовместим с подменой. В обычной прошивке предпочтительны `heap_alloc`/статические объекты, `MCFRAME_MAX_TASKS` ограничивает число отслеживаемых задач (по умолчанию 8).

## <a id="log"></a>Логирование

Заголовок: `src/os/log/log.hpp`, пространство имён `embed::log`.

```cpp
MCFRAME_LOG_INFO("net", "link up");
MCFRAME_LOG_ERROR("ota", "bad crc");
embed::log::Entry e;
Size n = embed::log::peek(&e, 1);   // прочитать старейшую запись, не удаляя
bool removed = embed::log::pop(e);   // забрать старейшую запись
```

- `Level`: `Error`, `Warn`, `Info`, `Debug` (макросы `MCFRAME_LOG_ERROR/WARN/INFO/DEBUG(tag, msg)`).
- `write(Level, const char* tag, const char* text)`, `write_u32(Level, tag, label, value)`, `from_isr(...)` — безопасная запись из прерывания; `set_level(Level)`, `level()`, `level_name(Level)`.
- Кольцевой буфер фиксированного размера (`MCFRAME_LOG_ENTRIES`, по умолчанию 8 записей; для STM32 slot — 1; `Entry` содержит уровень, тег и текст). `peek(Entry*, Size)` копирует до `Size` старейших записей (от старых к новым) **без удаления** — так читает shell-команда `log`; `pop(Entry&)` забирает старейшую запись с удалением; `pending()` возвращает число записей; `clear()` очищает. `MCFRAME_LOG_LEVEL` (0..3, по умолчанию 3 = Debug; для STM32 slot — 0 = Error) — порог сборки/рантайма. Строки форматируются заранее/в буфер — `printf`-стиля нет; формат и длина текста ограничены размером записи.

## <a id="nvs"></a>NVS

Заголовки: `src/os/nvs/nvs.hpp`, `src/os/nvs/nvs_cipher.hpp`; пространство имён `embed::nvs`.

```cpp
nvs::Config cfg;
cfg.storage = &storage;       // ota::Storage* — флеш-хранилище
cfg.bank_size = 4096;         // кратен page_size
cfg.cipher = &cipher;         // AesCtrHmac, опционально
nvs::Store store;
Status st = store.init(cfg);
nvs::Namespace ns = store.open_namespace("app");
uint32_t v = 42; Size len = 0;
st = ns.set("count", &v, sizeof v);
st = ns.get("count", &v, sizeof v, len);
st = ns.erase("count");
```

`Store`:
- `init(const Config&)` — просканировать банки, применить миграцию схемы, выбрать активный банк; ошибки `Corruption`, `HardwareError`, `NotSupported`.
- `get/set/erase_key/format/contains`, `set_blob`/`get_blob`, `key_count()`, `bank_seq()`, `max_value_len()`, `max_keys()`. `get(key, buf, cap, len)` возвращает `NotFound`, `Overflow` (буфер мал), `Corruption`; `set` проверяет допустимость ключа и длины (`InvalidArg`/`NoMemory`).
- `Namespace` (открывается по имени): `get/set/erase/contains/valid`; полный ключ — `"namespace/key"`. `open_namespace` возвращает `Namespace` (имя с недопустимыми символами — невалидный `Namespace`, `valid() == false`); максимум `kMaxNamespaceLen` = 15, `kMaxNameLen` = 31, `kMaxKeyLen` = 47, `kMaxKeys = MCFRAME_NVS_MAX_KEYS`, `kMaxValueLen = MCFRAME_NVS_VALUE_MAX` (по умолчанию 512 байт). Ключи/пространства — печатные имена без разделителей пути.

`Config`: `storage` (обязателен; хранилище должно быть смонтировано/готово), `bank_size` (>= page_size, кратен), `schema_version` (0 — не проверять), `migrate` + `migrate_ctx` (вызывается до первого чтения при переходе `from → to`; внутри можно пользоваться этим же `Store`), `cipher` (nullptr — новые значения без шифрования, старые незашифрованные читаются).

Формат и криптография:
- v3: банк — магия `NVB3` (`kBankMagic = 0x4E564233`), версия формата 3, флаг `kBankFlagEncrypted`; запись — `NVR2` (`kRecordMagic`), заголовок банка 32 байта, записи 24 байта, накладные расходы шифра до 32 байт. Два банка с переключением по `seq`; компакция при заполнении.
- `Cipher` — интерфейс `overhead()`, `seal(nonce, aad, aad_len, plain, plain_len, out, out_cap, out_len)`, `open(...)`, `open_legacy(...)`. `AesCtrHmac` — AES-256-CTR + HMAC-SHA256, `KeySize = 32`, `TagSize = 16`, `open_legacy` — чтение старых значений формата v2. Ключ передаётся при конструировании шифра; приложение отвечает за его хранение (не в NVS) и за ротацию.
- Миграция: `Store::init` читает банки v2, включая **зашифрованные** старые банки (через `open_legacy`), и переносит данные в v3 при записи/компакции — старые значения остаются доступны на чтение. Смена ключа/шифра без `open_legacy`-совместимого `Cipher` приведёт к `Corruption` для старых записей.
- NVS-запись — это транзакционная запись значения и тумбстона удаления; прерывание питания может оставить незавершённую запись, которую `scan()`/`init()` отбрасывает. NVS не защищает от отката версий и не является ФС; для файлов — littlefs.

## <a id="ota"></a>OTA и загрузчик

Заголовки: `src/os/ota/ota.hpp`, `ota_protocol.hpp`, `ota_storage.hpp`, `ota_transport.hpp`; `src/os/boot/boot.hpp`, `boot_app.hpp`, `boot_layout.hpp`. Пространства имён `embed::ota`, `embed::boot`. `ota::Storage` (`src/os/ota/ota_storage.hpp`) — абстракция флеш-хранилища (пары offset/size для метаданных и слотов); `ota::Transport` — транспорт приёма (кадры протокола), `Service::poll()` обслуживает его.

`ota::Config` (основные поля):
`storage`; `meta_offset`/`meta_size`; `meta_backup_offset`/`meta_backup_size` (резервная копия метаданных); `slot_offset[2]`/`slot_capacity[2]`; `active_slot`; `allow_active_erase` (по умолчанию false); `allow_downgrade` (false — anti-rollback); `transport`; `max_payload`; `frame_timeout_ms` (2000); `session_timeout_ms` (30000); `checkpoint_bytes` (4096); `erase_stall_ms` (2000); `bad_frame_nak_period_ms` (500); `verify_readback` (true); `verify_resume_prefix` (true); `require_signature`; `max_boot_attempts`; `note_base`; `verify_signature`/`signature_ctx` (см. ниже). Хранилище и транспорт должны пережить сервис.

`ota::Service`:
- `init(const Config&)` / `shutdown()` / `initialized()` / `config()`; `poll(uint32_t budget_ms)` — принять/обработать кадры и продвинуть сессию, не дольше бюджета; `serve(budget_ms)` для встроенного приёмника.
- `start_offset?`/`next_offset()`, `session_active()`, `session_slot()`, `slot_record(slot, SlotRecord&)`, `stats()`, `last_event()`, `iface()`.
- `boot_check(BootInfo&)` — прочитать метаданные и состояние загрузки; `confirm_running()` — приложение подтверждает успешный запуск (иначе загрузчик откатит после `max_boot_attempts`); `activate(slot)`, `rollback()`, `erase_slot(slot)`, `invalidate_slot(slot, detail)`, `verify_stored(slot, size, crc32, sha?)`.
- Приём: START/DATA/END/SIGN/ABORT/ERASE/VERIFY/ACTIVATE/CONFIRM/STATE/READ; сессия возобновляемая (checkpoint, prefix resume) с таймаутами. `activate`/`rollback` не трогают активный слот, если `allow_active_erase == false`.

Целостность и подпись:
- Политика загрузки задаётся `MCFRAME_BOOT_SECURITY=crc|sha|signed` (и `MCFRAME_IMAGE=flat|slot`); `crc` — CRC32, `sha` — SHA-256, `signed` — обязательная подпись. По умолчанию политика зависит от цели (см. `CMakeLists.txt`). На F4 загрузчик 32 КБ сам проверяет ECDSA-подпись по `MCFRAME_OTA_PUBLIC_KEY`; на F1/G4 загрузчик проверяет только маркер `kRecFlagSignOk` и hash (`boot::Config::marker_only_signature`), а подпись проверяет OTA-приёмник приложения.
- `ota::SignatureVerifier`:
  ```cpp
  using SignatureVerifier = bool (*)(void* ctx, uint8_t kind,
      const uint8_t* message, Size message_len,
      const uint8_t* signature, Size signature_len) noexcept;
  ```
  Модуль не знает алгоритм и не хранит ключей — verifier задаёт приложение. Подписывается 52-байтное сообщение (little-endian): `"MCFRAMEO" | image_size(4) | image_crc32(4) | fw_version(4) | sha256(32)`; требуется `HashKind::Sha256` в START (подпись CRC32 запрещена). Готовая реализация ECDSA-P256 — в `src/os/crypto/ecdsa.hpp` (`verify`, `sign`, `derive_public_key`, `is_valid_public_key`; открытый ключ и подпись — 64 байта, приватный ключ — 32). При `MCFRAME_BOOT_SECURITY=signed` загрузчик передаёт verifier в OTA-конфигурацию; при `require_signature` без verifier инициализация возвращает `InvalidArg`, кроме `boot::Config::marker_only_signature` (F1/G4 signed: загрузчик доверяет маркеру, OTA-приёмник обязан иметь verifier).
- Anti-rollback: при `allow_downgrade == false` загрузчик/OTA не принимают образ с `fw_version` ниже установленного; `boot::Loader::installed_version()` возвращает версию из метаданных, `BootInfo::fw_version` — версию образа. `fw_version` входит в подписываемое сообщение.
- Публичные крипто-модули `sha3`, `tdes`, `rsa`, `ecies`, `ecc`, `Rng` (`src/os/crypto/crypto.hpp`) собраны в библиотеке и покрыты host-тестами, но в прошивке и OTA не используются: это осознанно оставленный публичный API, а не мёртвый код. В загрузке и TLS задействованы SHA-256, AES, HMAC и ECDSA-P256.
- Резервная копия метаданных: `MCFRAME_META_BACKUP=AUTO|ON|OFF`. AUTO включает резерв для F4/G4/mock/F1 slot; на F1 flat OTA нет и резерв не нужен. При чтении выбирается запись с наибольшим `seq` среди основной и резервной копий (по каждому слоту); при записи обновляются обе копии, при расхождении — сначала основная, затем резервная; запись только в резервную копию при отсутствии основной сначала восстанавливает основную. Битый/устаревший экземпляр не теряет актуальное состояние слота.
- `ota::BootInfo`: `valid`, `slot`, `state`, `fw_version`, `image_size`, `image_crc32`, `boot_attempts`.

Загрузчик `embed::boot::Loader::instance()`:
- `init(const Config&)`, `evaluate(Decision& out)`, `step(Decision& out, uint32_t budget_ms)`, `validate_plausible(slot)`, `wait_for_host(budget_ms)`, `current_slot()`, `image_base()`, `installed_version()`, `static_bytes()`. `evaluate` читает метаданные/резервные регистры и решает, что грузить (в том числе откат после исчерпания попыток); `step` выполняет отложенную работу (ожидание хоста, стирание) в бюджете.
- `boot::Config` (основное): `max_boot_attempts` (3; должно совпадать с `ota::Config::max_boot_attempts`), `note_base` (5 — резервные регистры для отметки о попытке), `allow_unrecorded_image` (по умолчанию `MCFRAME_BOOT_REQUIRE_SIGNATURE == 0`; образ без метки, залитый программатором, грузится с ограниченным числом попыток; для «только OTA» выключите), `on_event`/`event_arg`; `verify_crc`/`verify_hash`/`require_signature` (выводятся из политики), `marker_only_signature` (F1/G4 signed — принимать маркер `kRecFlagSignOk` без встроенной ECDSA), `verify_signature`/`signature_ctx` (при `signed`), `fw_version` (версия собираемого загрузчика/прошивки для anti-rollback). `boot::Decision` — результат оценки (слот/действие).
- `boot_app.hpp`: `fill_ota_config(ota::Config&, const boot::Config&)`, `confirm_self(const boot::Config&)`, `ota_is_available(const boot::Config&)` — типовой мост «загрузчик → приложение»: приложение инициализирует OTA, после успешного старта вызывает `confirm_self`/`Service::confirm_running()`; если OTA недоступна (например, нет транспорта), загрузчик остаётся в рабочем режиме.

Сценарий приложения:

```cpp
ota::Service ota;
ota::Config cfg;
cfg.storage = &storage;
cfg.meta_offset = ...; cfg.meta_size = ...;
// ...
Status st = ota.init(cfg);
ota::BootInfo info;
st = ota.boot_check(info);       // если !valid — метаданных ещё нет
// ... работа приложения ...
ota.confirm_running();           // подтвердить запуск
// в цикле: ota.poll(10);
```

## <a id="power"></a>Питание и watchdog

Заголовок: `src/os/power/power.hpp`, пространство имён `embed::power`. Сторожевой таймер: `src/os/watchdog/watchdog.hpp`, `embed::watchdog`.

### Power Supervisor

```cpp
power::Config cfg;
cfg.allow_deep_sleep = true;
cfg.deep_sleep_min_ms = 8;
power::Supervisor& p = power::Supervisor::instance();
Status st = p.init(cfg);
auto lease = p.keep_awake();     // RAII: не давать уйти в STOP, пока нужен
```

- `Supervisor::instance()` — синглтон; `init(const Config&)`, `configure(const Config&)`, `initialized()`, `apply_config(const Config&)`, `on_tick()` (hook системного тика), `on_idle()` (вызывается из idle-контура: рассчитывает горизонт и решает Sleep/DeepSleep), `stats()`, `last_mode()`, `profile()`, `sysclk_hz()`, `keep_awake_count()`, `horizon_ms()`.
- `Config`: `profile` (`platform::PowerProfile`, статический выбор частоты; применяется в `init()` до старта тика); `allow_deep_sleep` (по умолчанию **false** — платформа обязана иметь вооружённый источник пробуждения, иначе устройство уснёт навсегда); `window_ms` (1000 — окно измерения нагрузки); `deep_sleep_min_ms` (8 — минимальный горизонт простоя, при котором STOP окупается); `deep_sleep_max_ms` (0 — без ограничения, иначе верхняя граница сна для самопроверки/сторожа).
- `keep_awake()` возвращает `Lease`; `Lease::held()`, `release()` (повторный release безопасен); держите lease на время активной работы (сеть, USB, обновление). `set_wake_hint_ms(ms)` — подсказка приложению/платформе, когда разбудить; `add_sleep_limit(const SleepLimit&, void* ctx)` — до `kMaxSleepLimits = 2` источников ограничений (таймеры, сторожи; callback сообщает предел горизонта).
- `Stats`: `windows`, `window_ms`, `busy_ms`, `idle_ms`, `load_percent`, `peak_load_percent`, `avg_load_percent`, `sleep_entries`, `deep_sleep_entries`, `deep_sleep_ms`, `refused_short`, `refused_keep_awake`, `refused_no_source`, `deep_sleep_failed`. `project_load_percent(load_percent, from_hz, to_hz)` оценивает нагрузку при смене частоты (нагрузка обратно пропорциональна частоте; >100% означает, что частота не выдержит).
- Глубокий сон разрешён, только если: горизонт >= `deep_sleep_min_ms` (+ гранулярность пробуждения), никто не держит `keep_awake`, платформа гарантирует источник пробуждения; иначе растут счётчики `refused_*`. После STOP `power` корректирует время ОС (SysTick в STOP не считает), платформа восстанавливает PLL/делители (F4/G4) и тактирование от LSE/LSI (F1). RTC wakeup на F4/G4 настраивает платформа (WUCKSEL/EXTI/NVIC, подъём по будильнику); на F1 вход в STOP выполняется в критической секции — не добавляйте в этот путь блокирующих вызовов. На F1 RTC (LSE/LSI) настраивается и работает и без глубокого сна; `MCFRAME_STM32_DEEP_SLEEP` (только F1, по умолчанию OFF) включает STOP-режим.

### Watchdog

```cpp
watchdog::Participant worker_wd;
worker_wd.init("worker", 1000, 100);   // имя, срок, минимальный интервал отметок
// в цикле worker:
worker_wd.check_in();
```

- `watchdog::Service`: `init(const Config&)`, `initialized()`, `start()`, `stop()`, `mode()`, `hardware_timeout_ms()`, `sleep_limit_ms()`, `allow_stall(uint32_t ms)` / `stall_left_ms()` (разрешить длительную операцию, например стирание флеша), `stats()`, `last_fault()`, `clear_fault()`, `rearm()`, `reset_cause()`. Участники регистрируются `Participant::init(name, timeout_ms, min_interval_ms = 0)`; `check_in()` — отметка (раньше `min_interval_ms` — `Busy`/учёт `early_checks`), `fail()` — добровольный отказ; `age_ms()`, `checks()`, `misses()`, `failed()`, `registered()`.
- `Mode`: `Off`, `Warning`, `Reset`. `Config`: `mode` (по умолчанию `Reset`), `check_period_ms` (100), `hw_margin_ms` (0 — авто), `sleep_safety_ms` (0 — авто), `max_stall_ms` (0 — длительные операции запрещены), `note_base` (1 — первый из четырёх резервных регистров для посмертной отметки; регистр 0 занят меткой часов RTC). Проверка идёт по тику; при `Warning` участники получают предупреждение, при `Reset` срабатывает аппаратный IWDG (если он заведён платформой). Сторож ограничивает глубокий сон: `sleep_limit_ms()` входит в горизонт; под запретом `allow_stall` вход в STOP не выполняется.
- `Stats`: `participants`, `checks`, `kicks`, `misses`, `early_checks`, `warnings`, `stalls`, `refused_stalls`, `deep_sleeps`, `slept_ms`, `rearms`, `max_late_ms`, `hardware`. `Fault`: `valid`, `cause`, `participant`, `late_ms`, `boot_count` — посмертная запись о предыдущей перезагрузке (резервные регистры `note_base`..`note_base+3`; в magic входит признак fault; на F1 — BKP). `reset_cause()` возвращает биты причины сброса платформы.
- Требования: каждый долгоживущий цикл должен иметь участника; `check_in()` вызывается чаще `timeout_ms`; для операций дольше срока — `allow_stall` (или обновляйте отметку); `Service` и `Participant` живут всё время работы. На F1/F4/G4 используется IWDG; на C3 — TWDT/esp_task_wdt (см. платформу).

## <a id="hal"></a>HAL и board facade

Заголовки: `src/hal/*.hpp`, `src/os/iplatform.hpp`, `src/os/config/dma_config.hpp`, `src/boards/pin_map.hpp`.

HAL — абстрактные интерфейсы (`virtual`, `noexcept`, возвращают `Status`), реализуемые платформенными адаптерами (`src/platforms/`). Основные:

| Интерфейс | Назначение |
|---|---|
| `IGpioPin` | режим/направление, `read`/`write`, прерывание по фронту (платформа) |
| `ISpi` | `transfer`/`read`/`write`, `lock`/`unlock` для общих шин, выбор устройства (`SpiDevice`) |
| `IUart` | `write`/`read`, консольный ввод-вывод (в т.ч. строчный для shell) |
| `II2c` | запись/чтение регистров, адрес устройства |
| `IAdc`, `IPwm` | АЦП и ШИМ |
| `IFlash` | чтение/запись/стирание страниц/секторов |
| `INvs` | `init`/`read`/`write`/`erase` — низкоуровневое key-value хранилище платформы (C3 — NVS ESP-IDF; STM32 — NVS v3) |
| `INetwork` | Wi-Fi: `init(NetworkConfig)`, `connect`, `disconnect`, `start_ap`, `scan`, `state`, `ap_running`, `subscribe`, `caps`; `NetState::{Off, Idle, Connecting, Connected, Ap, Error}`, `NetworkConfig{ssid, password}`, `ScanResult{ssid, rssi, channel}`, `NetEvent` |
| `IBle` | BLE: `init`, `set_role`, `advertise`/`stop_advertise`, `add_service`, `add_gatt_service` (по умолчанию `NotSupported`), `set_provisioning`/`provisioning_enabled`/`advertising`/`provisioning_status`, `set_value`, `notify`, `subscribe`, `scan_start`/`scan_stop`, `connect`/`disconnect`, `on_write`, GATT-клиент `discover_services`/`discover_chars`/`read_char`/`write_char`/`subscribe_notify`, `caps`; `BleConfig{name, mtu, security, bonding, auto_advertise, passkey}`, `BleSecurity::{None, JustWorks, Mitm}`, `BleEvent::Kind::{Connected, Disconnected, NotificationSent, ScanDone, Secured, Passkey, Error}` |

Правила: методы `noexcept` и не выделяют память; для неподдерживаемой операции — `NotSupported`; из ISR допустимы только документированные методы (обычно GPIO/SPI-передача); приоритеты/потокобезопасность — на стороне адаптера (`lock`/`unlock` шины). `IAdc`/`IPwm`/`II2c`-конкретные вызовы зависят от платы; смотрите `src/hal/` и `src/platforms/<platform>/`.

Фасад платы — `#include "board.hpp"`, затем `board::init()` и аксессоры. Фасады: `f103_generic`, `f407_generic`, `g431_generic`, `esp32c3`, `mock_generic`. Пример C3:

```cpp
board::init();
board::led().write(true);
board::spi1();        // embed::hal::ISpi&
board::console();     // IUart&
board::wifi();        // INetwork&
board::sockets();     // net::Factory&
board::tls();         // net::TlsFactoryT<4>&
board::nvs();         // INvs&
board::ble();         // IBle&
```

Для C3: `board::Uart/Console = hal::IUart`, `Spi = hal::ISpi`, `Pwm = hal::IPwm`, `Gpio = hal::IGpioPin`, `Nvs = hal::INvs`, `Network = hal::INetwork`, `Sockets = net::Factory`, `Tls = net::TlsFactoryT<4>`, `Ble = hal::IBle`; пины по умолчанию: LED 8, SPI MOSI 7/MISO 2/SCLK 6/CS 10, PWM 3 (переопределяются `BOARD_*_GPIO`). На F1/F4/G4 набор аксессоров — в `src/boards/<board>/board.hpp` (`led()`, `console()`, `spi1()`, `usb()`, `sd()`, `flash()`, `nvs()` и т.д.); `PinMap` из `src/boards/pin_map.hpp` проверяет конфликты назначения пинов на этапе компиляции. Платформенные особенности: DMA-карта (`dma_config.hpp`), NVIC/приоритеты прерываний и тактирование — в `src/platforms/`; тестовый HAL — `src/hal/mock/`.

## <a id="net"></a>Сеть

Заголовки: `src/os/net/socket.hpp` (контракт и `Factory`/`Listener`), `w5500.hpp`, `rndis_factory.hpp`, `rndis_lwip.hpp` (экспериментальный, в сборку не входит), `mqtt.hpp`, `http.hpp`, `sntp.hpp`, `dns.hpp`, `dhcp.hpp`, `tls.hpp`, `tls_mbedtls.hpp`, `ca_store.hpp`. Общее пространство имён `embed::net`.

### Контракт Socket

```cpp
Endpoint ep{};
Status st = factory.resolve("example.com", ep);       // DNS/IPv4
Socket* s = nullptr;
st = factory.create(Protocol::Tcp, s);
st = s->connect(ep, 3000);
Size sent = 0;
st = s->send(data, len, sent);       // частичная запись: Ok, sent <= len
Size got = 0;
st = s->recv(buf, cap, got, 1000);   // Timeout — данных пока нет, сокет жив
s->close();
```

- `Endpoint { uint8_t addr[4]; uint16_t port; }`, `Protocol::{Tcp, Udp}`. `Factory::create(Protocol, Socket*&)` — взять сокет из пула (`NoMemory` при исчерпании); `Factory::resolve(const char* host, Endpoint&)` — IPv4/DNS.
- `Socket`: `connect(remote, timeout_ms)`; `send(data, len, sent)`; `recv(data, cap, received, timeout_ms)`; `send_to`/`recv_from` (UDP); `close()`; `open()`; TCP-сервер: `listen(port)`, `listen_on(port, bind_ipv4[4])`, `accept(Socket*&)`, `peer(Endpoint&)`. Неподдерживаемое — `NotSupported`.
- Единый контракт (эталон — W5500):
  - `sent`/`received` обнуляются на входе и на любом выходе содержат число реально переданных/принятых байт; при ошибке после частичной записи `sent` сохраняет переданное.
  - `connect`/`recv`/`recv_from` ждут не дольше `timeout_ms` и возвращают `Timeout` только по истечении срока; `timeout_ms == 0` — один неблокирующий опрос. Таймаут `recv` не закрывает сокет и не теряет данные — вызов можно повторить.
  - `send`: частичная запись — `Ok` и `sent <= len`; `Ok` с `sent == 0` допустим только при `len == 0`; нет прогресса при `len > 0` — `Busy` (буфер занят) или `Timeout`, сокет остаётся открытым.
  - Закрытие/фатальная ошибка: сокет становится closed (`open() == false`, слот пула освобождается); `recv` при закрытии соединения возвращает `Unavailable` с `received == 0`. Неудачный `connect` (таймаут/ошибка) закрывает сокет. Таймаут ожидания данных и `Busy` сокет не закрывают.
- `Listener`: `open(Factory&, port)`, `open(Factory&, port, const uint8_t bind_addr[4])` (требует поддержки `listen_on`, иначе `NotSupported` — молча слушать все интерфейсы нельзя), `accept(Socket*&)`, `rearm()` (переоткрыть слушающий сокет, сохраняя bind), `close()`, `listening()`. На W5500 один и тот же аппаратный сокет используется для listen/accept, поэтому после `accept` нужен `rearm()`.

### TCP-сервер и TCP shell (аутентификация)

Заголовок: `src/os/shell/net_shell.hpp`, пространство имён `embed::shell`.

```cpp
shell::TcpServer::Config cfg;
cfg.port = 2323;
cfg.token = "длинный-случайный-токен";
cfg.bind_interface = true;
cfg.bind_addr[0] = 192; cfg.bind_addr[1] = 168; cfg.bind_addr[2] = 0; cfg.bind_addr[3] = 10;
// net::Factory& factory — фабрика сокетов платы (W5500, ESP32-C3 и т.п.)
// console — shell::Console из раздела «Shell».
shell::TcpServer srv(factory, console);
Status st = srv.begin(cfg);     // требует доступного календарного таймера (OsTimer::TimeAvailable)
// в цикле приложения:
srv.poll();
```

- `TcpServer::Config`: `port` (обязателен, != 0); `token` (обязателен; длина `kTokenMin = 8` .. `kTokenMax = 64`; только печатные ASCII 0x21..0x7E); `auth_timeout_ms` (30000); `max_auth_attempts` (1..10, по умолчанию 3); `allow_dangerous` (false — опасные команды в TCP-сессии запрещены); `bind_interface` + `bind_addr[4]` (обязательный bind к конкретному IPv4, ненулевой адрес; иначе `InvalidArg`); `allow_peers` + `allow_addr[4]`/`allow_mask[4]` (необязательный фильтр подсети).
- `begin(cfg)` → `InvalidArg` (порт/токен/адрес/попытки/маска), `AlreadyExists` (уже слушает), `Unavailable` (нет таймера/фабрики), `NotSupported` (транспорт не умеет `listen_on`); `poll()` принимает одного клиента, проверяет peer, печатает приглашение `Token:`, читает токен с таймаутом и числом попыток, затем передаёт сокет в `TcpConsole`; `end_client()`, `listening()`, `connected()`, `state()` (`Closed/Listening/Authenticating/Shell`).
- `TcpConsole::attach(net::Socket&, Console&, bool allow_dangerous = false)` сохраняет writer/restricted-состояние консоли, включает `restricted` (если `allow_dangerous == false`), сбрасывает ввод/историю; `poll()` читает байты с таймаутом и подаёт их в `Console::feed`; при закрытии/ошибке возвращает `false`; `detach()` восстанавливает консоль; `attached()`, `console()`. Токен и ограничение опасных команд — обязательные элементы безопасности: TCP-сессия по умолчанию restricted, `--yes` от пользователя не отменяет restriction.
- Ограничения: TCP shell рассчитан на один клиент; токен не хранится в NVS (задаёт приложение); при `allow_dangerous == true` учитывайте, что `reboot`, `ota activate/rollback` требуют ещё и `--yes`. Аутентификация защищает только от случайного доступа — используйте доверенную сеть/шифрующий транспорт для чувствительных устройств.

### W5500

`src/os/net/w5500.hpp`, классы `W5500Config`, `W5500Core`, `W5500Socket`, `W5500FactoryT<N>` (алиас `W5500Factory<N>`), `W5500DhcpClient`, `W5500DnsClient`; встроены в `net::Factory`.

```cpp
W5500Config cfg;                 // mac/ip/gw/mask/dns, use_dhcp
cfg.use_dhcp = true;
W5500FactoryT<4> factory;
Status st = factory.init(cfg);   // link_up/wait_link, DHCP при use_dhcp
factory.poll();                  // обслуживание DHCP/линка
Socket* s = nullptr;
factory.create(Protocol::Tcp, s);
```

- Аппаратные сокеты W5500: 0..5 — приложению, 6 — DNS, 7 — DHCP; максимум 6 прикладных сокетов. `init(cfg)` проверяет линк и при необходимости поднимает DHCP; `link_up(bool&)`, `wait_link(want_up, timeout_ms)`, `irq_pending()`, `renew_dhcp(timeout_ms)`, `dhcp_valid()`, `dhcp(timeout_ms)`. `W5500FactoryT<N>` — шаблон по числу слотов; `create`/`resolve` из `Factory`.
- TCP-сервер — через `net::Listener`; после `accept` — `rearm()`. `peer()` возвращает адрес клиента. Контракт сокета (см. выше) реализован полностью, включая частичную запись и таймауты. DHCP renewal, DNS, ARP и таймауты SEND — внутри; при потере линка сокеты закрываются, приложение переподключается. HIL с реальным модулем не зафиксирован.

### RNDIS

`src/os/net/rndis_factory.hpp`: `RndisNetConfig`, `RndisFactory`, `RndisSocket` (наследник `Socket`, состояние TCP `Closed/SynSent/Established/FinWait/ClosedByPeer`), `RndisFactory` принимает `Pump` (`Status(*)(void*)`) для прокачки USB-пакетов. `init()`, `dhcp(timeout_ms)`, `poll()`, `create(Protocol, Socket*&)`, `resolve(host, Endpoint&)`, `dhcp`; поддерживает ARP, IPv4, DHCP server/lease (для хоста), UDP и минимальный TCP. `rndis_lwip.hpp` — альтернатива с lwIP для полноценного стека (экспериментально, в сборку не входит, `MCFRAME_RNDIS_LWIP_DHCP` включается вручную).

- RNDIS-фабрика — минимальный TCP для 1–2 сокетов: нет SACK, очереди ретрансмиссий и полноценного окна; FIN после данных обрабатывается корректно (данные не теряются), но приложение обязано уметь повторять `recv` и обрабатывать `Unavailable`/`Timeout` по контракту. `pump` должен периодически вызываться (Loopback/USB receive); `poll()` разбирает входящие кадры. IPv4-only. `rndis_lwip` — экспериментальный и в сборку не входит; для HTTPS/больших потоков используйте платформенный стек (например, lwIP на C3). HIL не зафиксирован.

### MQTT

`embed::net::mqtt::Client<N>` (`src/os/net/mqtt.hpp`), `Config`, `Message`, callback `MessageCallback`.

- `Config`: `host` (домен или IPv4), `port` (1883), `client_id`, `username`, `password`, `keepalive_s`, will-поля (`will_topic`/`will_message`/...), `clean_session`, `auto_reconnect`, `reconnect_backoff_ms`; пустой `client_id`/NULL — по правилам MQTT (генерируется клиентом? проверьте заголовок). `init(Factory&, const Config&)`, `set_callback(MessageCallback, void* ctx)`, `connect(timeout_ms = 5000)`, `reconnect(timeout_ms = 5000)`, `connected()`, `publish(topic, payload, payload_len, qos = 0, retain = false)`, `subscribe(topic, qos = 0, ...)`, `poll(timeout_ms = 1000)`, `ping(timeout_ms = 5000)`, `disconnect(timeout_ms = 1000)`, `close()`, `packet_id()`, `connected()`.
- MQTT 3.1.1: QoS 0/1/2, подтверждения PUBACK/PUBREC/PUBREL/PUBCOMP, keepalive (`poll()` и `ping()`), LWT, подписка/входящие PUBLISH с разбором в callback; входящие QoS2 подтверждаются. Всё в статическом буфере `Client<N>` (N — размер рабочего буфера, по умолчанию выбирает вызывающий; для больших payload увеличьте N). Не поддерживает MQTT 5. Один клиент на задачу; `poll()` регулярно; `auto_reconnect` с backoff. TLS: создайте `Client` с `TlsFactoryT` в качестве `Factory` или используйте TLS-фабрику как транспорт (см. TLS).

### HTTP

`embed::net::http` (`src/os/net/http.hpp`): `Url`, `parse_url(const char* url, Url&)`, `Request { method, url, headers, body, body_len }`, `Response { status, content_length, content_type, chunked, has_content_length }`, `BodySink = bool (*)(void* ctx, const uint8_t* data, Size len)`, `Client<N>`.

- `Client<512>::request(Factory&, const Request&, Response&, BodySink, void* ctx, uint32_t timeout_ms)`; `get(factory, url, resp, sink, ctx, timeout_ms)`, `post(factory, url, body, len, resp, sink, ctx, timeout_ms)`; `enable_tls(bool on = true)`. Тело отдаётся потоково через `BodySink` (Content-Length, chunked, чтение до EOF); заголовки разбираются в `Response`; промежуточные ответы 1xx пропускаются (до 8 подряд), затем читается финальный ответ; HTTPS требуется TLS-фабрика (`TlsFactoryT`) и `enable_tls(true)`, без них `NotSupported`. Редиректы не выполняются; запрос/ответ ограничены статическим буфером N; заголовки — как переданы (включая Host/Connection). `parse_url` — http/https, host, port, path.

### SNTP и DNS

- SNTP (`embed::net::sntp`, `sntp.hpp`): `query(Factory&, server, timeout_ms, Result&)` — получить время без изменения системных часов; `sync(Factory&, server, timeout_ms, Result&, const TimeWindow& window = TimeWindow{})` — проверить попадание в окно (по умолчанию 2020..2100), обновить `OsTimer` (`SyncTime`) и сохранить в RTC (`rtc::WallClock::persist()`). `TimeWindow` — допустимый диапазон epoch; при выходе — `InvalidArg`/ошибка. UDP/порт 123; требуется `Factory`.
- DNS (`DnsClient`, `dns.hpp`): `resolve(Socket&, const uint8_t dns[4], const char* host, Endpoint&, timeout_ms)` — A-запись через указанный UDP-сокет и сервер; ручной `build_query`/`parse_answer` доступен для тестов. Фабрика (`W5500FactoryT`, lwIP-фабрика) обычно делает это сама через `Factory::resolve`. Поддерживается CNAME-цепочка (до 8 переходов; петля/переполнение — ошибка). Ограничения: только A (IPv4), без DNSSEC; кэша нет; таймауты/повторы — за вызывающим.

### TLS

`net::TlsFactoryT<N>` (`tls.hpp`) — прозрачный `Factory`, оборачивающий базовую фабрику и TLS-провайдер; выдаёт `TlsSocket`, который ведёт себя как `Socket` (частичная запись/таймауты из общего контракта). `TlsConfig` (CA-сертификат/`ca_len`, проверка `verify`, `alpn`) задаётся через `set_config`; `TlsSession` — сессия `send`/`recv`/`close`; `TlsProvider` — интерфейс провайдера (`start(raw, remote, host, cfg, timeout_ms)`). Фабрика запоминает `host` из `resolve(host, ep)` для эндпоинта и передаёт его провайдеру; при `verify == true` проверяются цепочка CA и hostname, повторное подключение к тому же эндпоинту сохраняет привязку host.

- STM32: `MbedTlsProvider<N>` (`tls_mbedtls.hpp`), при `MCFRAME_MBEDTLS=ON`; сабмодуль mbedTLS, Python-зависимости из `requirements-mbedtls.txt`; F4 — TLS помещается в слот 320 КБ, G4 — нет (48 КБ). `MCFrame::Tls` — интерфейсная цель CMake; при `MCFRAME_MBEDTLS=ON` она экспортируется в установленном пакете, а `MCFrameConfig.cmake` делает `find_dependency(MbedTLS CONFIG)` и находит mbedTLS в том же префиксе (`../MbedTLS`). TLS-клиент; серверный режим и mTLS-ключи не предоставляются.
- C3: `board::tls()` (`net::TlsFactoryT<4>`) использует штатный TLS ESP-IDF (TLS 1.2, IPv6 выключен; TLS 1.3 отключён в конфигурации).
- `CaStore` (`ca_store.hpp`): `add`, `remove`, `clear`, `config`, `save`, `load` — хранение корневых сертификатов; провижининг возможен через NVS/BLE/USB/OTA. Помните лимит значения NVS (`MCFRAME_NVS_VALUE_MAX`, 512 байт) — большой CA-бандл в один ключ не влезает; храните его в другом месте/нескольких записях.
- Соединение: `connect` и TLS handshake укладываются в общий дедлайн `timeout_ms` (не удваивают его); при ошибке handshake сокет закрывается, возвращается ошибка провайдера. Проверка CA и hostname — при `verify == true`; без проверки (false) соединение не защищено от MITM. HIL для STM32 TLS не зафиксирован; C3 HIL — в чеклисте.

### ESP32-C3 lwIP

На C3 WiFi-транспорт — штатный lwIP (BSD sockets) с пулом `net::Factory` (4 сокета и т.д.); `INetwork` реализует Wi-Fi STA/AP/scan. Ограничения: IPv4, TLS только 1.2, IPv6 выключен. `Factory::resolve` использует DNS lwIP. Радио и TLS требуют HIL.

## <a id="usb"></a>USB

Заголовки: `src/os/usb/usb.hpp`, `cdc_acm.hpp`, `cdc_transport.hpp`, `dfu.hpp`, `dfu_storage.hpp`, `msc.hpp`, `rndis.hpp`, `composite.hpp`; пространство имён `embed::usb`.

- `Port` — обработчик EP0/событий USB (setup callback), вызывает `Device`; `Device` — набор интерфейсов/функций (CDC, DFU, MSC, RNDIS) и дескрипторов; `composite` собирает несколько функций в одно устройство. Неподдерживаемый setup-запрос → STALL.
- CDC ACM: интерфейс iface 0 + iface 1, EP 0x81 (notify), 0x01 (OUT), 0x82 (IN); `cdc::AcmTransport` (max payload 252 байта) — транспорт для протокола OTA/консоли, `cdc::AcmConsole` — консоль/shell поверх CDC. Line coding, SET/GET_LINE_CODING и обычный поток данных.
- DFU: iface 0, EP0 only; `dfu`-устройство и `dfu::StorageTarget(storage, slot_offset, slot_capacity)` — приём образа в слот; состояния DFU (IDLE/DNLOAD/DNLOAD-SYNC/MANIFEST/UPLOAD/ERROR), команды DNLOAD (с переходом в DNLOAD-SYNC после приёма данных), GETSTATUS, MANIFEST, UPLOAD. Загрузчик и прошивка используют один `ota::Storage`.
- MSC: `msc`-функция (CBW/CSW, READ(10)/WRITE(10)); `handle_cbw(cbw, len, hal, out_data, out_len)` — основная точка обработки; транспорт блочного устройства для хоста. Показ/извлечение, sense-коды и hotplug — за платформой.
- RNDIS: `rndis.hpp` — USB-функция, обменивающаяся Ethernet-кадрами с `net::RndisFactory` (или экспериментальным `rndis_lwip`, не входящим в сборку); RNDIS control (INITIALIZE/QUERY/SET/RESET/keep-alive) и data-каналы.
- Платформы: STM32F4 OTG FS — полл-адаптер (PA11/PA12 AF10, EP0 64 байта с разбиением long setup, буферизация OUT); STM32G4 USB FS — PMA-адаптер, использует `board::usb()`; G4 PMA/BCDR и composite требуют HIL. G4 USB и RNDIS на железе не проверены.
- Владение: `Device`/`Port` и буферы EP — статические, живут всё время; `Port` не может одновременно обслуживать два хоста; `cdc::AcmTransport` и OTA-транспорт должны быть остановлены при отключении/сбросе USB (сброс хоста закрывает каналы). USB host-режим не поддерживается. `tests/test_usb.cpp` использует `MockHal` для протокольных тестов.

## <a id="fs"></a>ФС (SD и littlefs)

Заголовки: `src/os/fs/block_device.hpp`, `littlefs.hpp`; адаптер SD — `src/platforms/stm32/sd_spi.hpp` (класс `Card`: `init`, `read`, `write`, `poll` для hotplug и вспомогательные методы; SPI-команды CMD0/CMD8/ACMD41/CMD58, 512-байтные блоки, SDHC-адресация). Точный набор методов — в заголовке платформы.

`embed::fs::BlockDevice`:

```cpp
virtual uint32_t block_count() const noexcept = 0;
virtual uint32_t block_size() const noexcept = 0;
virtual Status read(uint32_t lba, void* data, uint32_t count) noexcept = 0;
virtual Status write(uint32_t lba, const void* data, uint32_t count) noexcept = 0;
virtual Status erase(uint32_t lba, uint32_t count) noexcept; // по умолчанию NotSupported
virtual Status sync() noexcept;                                // по умолчанию Ok
virtual bool present() const noexcept;                         // по умолчанию true
```

`LittleFs<BlockSize = 512, Lookahead = 32>` (`LFS_NO_MALLOC`, все буферы статические; для SD `BlockSize=512`, для NOR-флеша `BlockSize=4096`):

```cpp
fs::LittleFs<512> lfs;
Status st = lfs.format(sd);       // РАЗРУШАЕТ данные
st = lfs.mount(sd);
uint8_t buf[64]; Size got = 0;
st = lfs.write_file("/cfg.bin", data, len);
st = lfs.read_file("/cfg.bin", buf, sizeof buf, got);
st = lfs.rename("/a", "/b");
st = lfs.remove("/a");
st = lfs.mkdir("/dir");
lfs.unmount();
```

- `mount(BlockDevice&)` (`AlreadyExists` если уже смонтирован; `prepare` проверяет `present`, `block_size == BlockSize`, `block_count != 0`, иначе `NotSupported`/`InvalidArg`/`Unavailable`); `format` (сначала unmount; стирает), `unmount`, `mounted`; `read_file(path, data, cap, Size& got)` (`got` — сколько прочитано; ошибки — `Status`), `write_file(path, data, len)`, `remove`, `rename`, `mkdir`, `raw()`.
- littlefs 2.x: формат/монтирование, атомарность через copy-on-write; ошибки маппятся в `Status` (`LFS_ERR_NOENT→NotFound`, `NOSPC/NOMEM→NoMemory`, `CORRUPT→Corruption`, `IO→HardwareError`). `erase` вызывается только `format`/компакцией; для NOR SD-адаптер должен честно стирать сектора. **Не потокобезопасно**: доступ из одной задачи или под `mutex`; SD и W5500 на общем SPI1 — используйте `lock`/`unlock` шины и разные CS (HIL обязателен). FAT не поддерживается. `tests/test_littlefs.cpp` — host-проверки (12 проверок).

## <a id="shell"></a>Shell

Заголовок: `src/os/shell/shell.hpp`, `net_shell.hpp`, `shell_builtins.cpp`, `shell_ota.hpp`, `shell_diag.hpp`, `shell_watchdog.hpp`; пространство имён `embed::shell`.

```cpp
static void out(void*, const char* s) noexcept { /* запись в UART */ }
shell::Console con;
con.init(out, nullptr);
Size n = 0;
const shell::Command* cmds = shell::builtins(n);
con.add(cmds, n);                 // таблицы команд (help/ps/free/stats/log/reboot)
con.execute("ps");                // выполнить строку
// из UART/USB/TCP: for (const char* p = line; *p; ++p) con.feed(*p);
```

- `Console`: `init(Writer, void* ctx)`, `add(const Command*, Size count)`, `feed(char c)` (побайтовый ввод), `execute(const char* line)`, `write(const char*)`, `write_hex(const void*, Size)`, `prompt()`, `help()`, `command_count()`, `bind_writer(Writer, void*)`, `writer()`, `writer_ctx()`, `set_echo(bool)`, `echo()`, `set_restricted(bool)`, `restricted()`, `copy_commands(const Console&)` (для TCP-сессии; `bool`), `reset_input()`, `clear_history()`. `Writer = void (*)(void* ctx, const char* text) noexcept`. Максимальная строка `kLineMax = 128`, история `kHistoryMax = 8`, до `kMaxTables = 6` таблиц команд; таблица сверх лимита отклоняется с сообщением. `status_text(Status)` — человекочитаемая строка статуса.
- `Command { const char* name; const char* help; void (*run)(Console&, const char* args); uint8_t flags = 0; const char* args_hint = nullptr; }`; флаг `kCommandDangerous = 0x01`; `args_hint` — допустимые слова-аргументы через пробел для Tab-дополнения. `has_confirmation_flag(const char* args)` проверяет отдельное слово `--yes`.
- Редактор строки: UTF-8-редактирование, история (стрелки вверх/вниз), tab-дополнение имён команд и аргументов по `args_hint`, Backspace, Ctrl+A/E/U/W, Ctrl+C (отмена ввода), обработка CR и LF с нормализацией вывода в CRLF, восстановление после переполнения строки. В `restricted`-режиме команды с `kCommandDangerous` не исполняются; вне restricted опасная команда без `--yes` отклоняется с подсказкой; `help` помечает `[requires --yes]`.
- Встроенные команды: `help`, `ps` (выровненные колонки: состояние/приоритет/CPU/стек), `free` (heap: total/free/largest/frag + пул стеков), `stats` (планировщик/питание), `log` (кольцо логов, читает `peek` и не разрушает его), `version` (`MCFrame <ver> image=<flat|slot> built <date>`; без compile definitions — `dev`/`unknown`), `reboot` (опасная). Диагностика (`shell_diag.hpp`): `power` (состояние, нагрузка, источник RTC, причина пробуждения), `net` (линк/DHCP/DNS/маршрут — через провайдер приложения). `shell_ota.hpp`: `ota [status] | ota activate <0|1> --yes | ota rollback --yes`. `shell_watchdog.hpp`: `wd` (участники, последний fault). `shell::add_ota_commands`/`add_watchdog_commands`/`add_diagnostics_commands` подключают таблицы; приложение может добавлять свои. В примере задача shell имеет стек 768 слов (3 КБ) — минимальный рекомендуемый размер.
- Опасные действия всегда требуют явного `--yes` (в т.ч. `ota activate`/`rollback`), restriction — отдельный уровень для недоверенного канала (TCP). `Console` не потокобезопасен — один владелец (задача shell или TCP-сессия). Буферы фиксированные; аргументы после имени команды передаются строкой, разбор — на команде.

## <a id="c3"></a>Платы и ESP32-C3

Фасады плат — `src/boards/{f103_generic,f407_generic,g431_generic,esp32c3,mock_generic}/board.hpp`, общий `pin_map.hpp`. Для C3: пины LED 8, SPI MOSI 7/MISO 2/SCLK 6/CS 10, PWM 3; интерфейсы см. [HAL](#hal).

ESP-IDF-проект: `firmware/esp32c3/` (`components/mcframe/`, `main/`, `partitions.csv`, `sdkconfig.defaults`, `build.sh`). Требуется ESP-IDF 6.0.2. Разделы: `nvs` 16 КБ, `otadata` 8 КБ, `phy_init` 4 КБ, `factory` 1.25 МБ, `ota_0`/`ota_1` по 1.25 МБ. Сборка: `./firmware/esp32c3/build.sh` или `idf.py set-target esp32c3 && idf.py build`; прошивка/монитор — `idf.py flash monitor`.

Wi-Fi shell:

- `wifi` — показать состояние/подключение; `wifi <ssid>` — подключиться (пароль запрашивается отдельно и вводится с маскированием, не отображается и не попадает в аргументы команды); `wifi scan` — асинхронное сканирование с выводом SSID/RSSI/канала.
- Ограничения: SSID до 32 байт, пароль до 64; проверка допустимых символов; ошибки — `SsidEmpty/SsidTooLong/SsidBadChar/PasswordEmpty/PasswordTooShort/PasswordTooLong/PasswordBadChar/PasswordBadHex`.
- Хранение: `wifi_credentials_c3.hpp` — `check_ssid`, `check_password`, `check_credentials`, `credential_error`, `WifiCredentials{ssid[33], password[65]}`, `current_credentials()`, `load_credentials()`, `SaveResult::{Ok, Invalid, HardwareError, PasswordNotPersisted}`, `save_credentials()`, `nvs_encryption_enabled()`. В `firmware/esp32c3/sdkconfig.defaults` включено `CONFIG_NVS_ENCRYPTION=y` (XTS-AES, ключ из HMAC eFuse block 2), поэтому пароль по умолчанию сохраняется в зашифрованном NVS. Если шифрование отключить, пароль **не сохраняется** в NVS (только RAM, `PasswordNotPersisted`), и после перезагрузки Wi-Fi нужно настроить заново. Это осознанное ограничение платформы — не отключайте шифрование NVS ради удобства.
- `board::wifi()` (`INetwork`) — STA/AP/scan; `NetEvent` сообщает о подключении/отключении. `board::sockets()` — lwIP-фабрика (4 сокета), `board::tls()` — TLS 1.2, IPv6 выключен. Wi-Fi/BLE и радио C3 требуют HIL.

BLE: `board::ble()` (`IBle`): `init(BleConfig)`, `advertise`, `subscribe`, `scan_start/scan_stop`, `connect`/`disconnect`, GATT-клиент (discover/read/write/notify), `caps()`. Безопасность задаётся `BleConfig::security` (`None`/`JustWorks`/`Mitm`), `bonding`, `passkey` (0 — случайный на пару, выводится `BleEvent::Passkey`) и `auto_advertise`; в приложении C3 по умолчанию `Mitm`. BLE-стек — NimBLE (ESP-IDF), Security Manager включён (`CONFIG_BT_NIMBLE_SECURITY_ENABLE=y`, `SM_LEGACY=y`, `SM_SC=y`, `SM_SC_DEBUG_KEYS=n`): в Mitm-режиме passkey выводится в serial-консоль (`BleEvent::Passkey`), клиент вводит его у себя; до шифрованного/аутентифицированного pairing запись SSID/Password отклоняется (флаги write ENC|AUTHEN). `BleConfig::bonding` поддерживается драйвером, но в приложении C3 bonding выключен. BLE-провижининг: служба с UUID `6d636672-...`, записи SSID/Password/Command и чтение Status+notify (реализация — `firmware/esp32c3/components/mcframe/`); реклама и запись открываются только на время окна `ble prov [1..600]`, при закрытии реклама останавливается, а записи отклоняются. Произвольный GATT-сервер не поддерживается; BLE-провижининг и pairing требуют проверки на железе.

Shell C3: `wifi`, `wifi scan`, `status` (показывает `creds=set|missing`, состояние Wi-Fi/BLE и окно провижининга), `ble scan|adv|stop|prov [1..600]` (без аргументов — состояние и подсказка `ble prov 120`), `ota <https-url>` (без URL — справка с примером), `heap`, `tasks`, `reset`, `power`, `help`, `reboot` (через общий shell). HTTPS-OTA встроена (ISRG Root X1) и выполняется в отдельной задаче (стек 8192 байт, приоритет 3); shell остаётся отзывчивым, прогресс/ошибки печатаются через `ota_poll()`. Подпись образа не проверяется (`SECURE_SIGNED_APPS`/`SECURE_BOOT` выключены); новый образ стартует `PENDING_VERIFY` и подтверждается после 60 с health-check (shell heartbeat, Wi-Fi/BLE, heap ≥ 8192), при сбое или перезагрузке до подтверждения — откат. Anti-rollback по версии выключен. Прошивка занимает менее 1.25 МБ (бюджет проверяется сборкой). Wi-Fi/BLE/OTA на железе не проверялись — см. HIL.

## <a id="rust"></a>Rust FFI

Заголовок: `src/os/rust/rust_bridge.hpp`, приложение `rust/mcframe_app`, интеграция — `CMakeLists.txt` (`MCFRAME_RUST_APP=ON`). Пространство имён `embed::rust`.

```cpp
// C++: после инициализации платформы/ОС
embed::rust::run();        // если Rust-приложение слинковано; no-op/false иначе
```

- `run()` — точка входа Rust (вызывает `mcframe_rust_main`); `available()` — слинковано ли Rust-приложение. Rust-сторона: `no_std`, без `alloc`/`libc`, `#[no_mangle]` C ABI; сборка статической библиотеки `libmcframe_app.a` и линковка через `-DMCFRAME_RUST_APP=ON` (toolchain — `nightly-2026-07-22` + `rust-src`; цели F1 `thumbv7m-none-eabi`, F4/G4 `thumbv7em-none-eabihf`).
- C ABI: `mc_log`, `mc_sleep_ms`, `mc_yield`, `mc_uptime_ms`, `mc_epoch_seconds`; ресурсы и операции: `mc_gpio_register/configure/set/get`, `mc_spi_register/transfer`, `mc_i2c_register/write/read`, `mc_nvs_register/read/write/erase`, `mc_net_register/socket/resolve/connect/send/recv/close`, `mc_usb_register/write/read`. C++ регистрирует объекты через `..._register`, Rust получает числовые хэндлы вида `(generation << 4) | slot`; при повторной регистрации слота generation увеличивается, поэтому устаревший хэндл после закрытия/повторного использования отклоняется (операция возвращает `-1`/ошибку). Объект всё равно должен оставаться живым, пока используется хэндл. Ёмкости реестров: gpio 8, spi 4, i2c 4, nvs 4, net 2, sock 8, usb 2. `ffi::Socket` (RAII `Drop` закрывает сокет), `ffi::Nvs` (ключ передаётся с NUL; NVS-значения ограничены `MCFRAME_NVS_VALUE_MAX`).
- Ошибочные коды FFI — те же `Status`; `available() == false` без `MCFRAME_RUST_APP`. Сборка: `CARGO_HOME=../../.cargo-home cargo build --release --locked -Z build-std=core --target <triple>` из `rust/mcframe_app`; host smoke — `tests/test_rust_bridge.cpp` (линковка с C++-заглушками). Rust не поддерживает C3.

## <a id="build"></a>Сборка, CMake и макросы

`build.sh`:

```text
./build.sh <mock|stm32|stm32f4|stm32g4|esp32c3> <Debug|Release> [доп. аргументы CMake]
```

Артефакты — в `.build/<target>/`; аргументы после типа/конфигурации передаются в CMake. `DEBUG`/`RELEASE`: `mbedtls` для F4/G4 включается автоматически при наличии сабмодуля и Python-зависимостей; `MCFRAME_MBEDTLS=OFF/ON` — принудительно. `ctest --test-dir .build/mock --output-on-failure` — host-тесты (перечень: `ctest --test-dir .build/mock -N`; число растёт).

Фазы целей (`tools/target_plan.py`): `mock`/`stm32` — завершены (F1: flat/slot), `stm32f4`/`stm32g4` — Phase 3 (self-test phase2/phase3 + загрузчик), `esp32c3` — Phase 7 (host-stub, прошивка через ESP-IDF). Установка SDK: `cmake --install .build/mock --prefix /path/to/prefix`, затем во внешнем проекте `find_package(MCFrame CONFIG REQUIRED)` и `target_link_libraries(app PRIVATE MCFrame::MCFrame)`; пакет содержит заголовки платформы/плат (`platforms/`), littlefs (`os/fs/lfs.{c,h}`), платы (`boards/`) и `MCFrameConfig.cmake`. При `MCFRAME_MBEDTLS=ON` в пакет устанавливаются `MCFrame::Tls` и mbedTLS; `MCFrameConfig.cmake` делает `find_dependency(MbedTLS CONFIG)` и находит его в том же префиксе (`../MbedTLS`), а потребитель линкует `MCFrame::Tls`, подключает `os/net/tls_mbedtls.hpp` и создаёт `MbedTlsProvider<N>`.

Основные CMake-опции:

| Опция | Значения/по умолчанию | Назначение |
|---|---|---|
| `MCU_TARGET` | `mock`, `stm32`, `stm32f4`, `stm32g4`, `esp32c3` | цель/архитектура |
| `CMAKE_BUILD_TYPE` | `Debug`, `Release` | оптимизация |
| `MCFRAME_IMAGE` | `flat` (по умолчанию) / `slot` | схема образа example_fw |
| `MCFRAME_BOOT_SECURITY` | `crc` / `sha` / `signed` | политика целостности загрузки; раскрывается в `MCFRAME_BOOT_VERIFY_HASH`/`MCFRAME_BOOT_REQUIRE_SIGNATURE` |
| `MCFRAME_MAX_CORES` | 1 | ячеек ядер; SMP не поддерживается, любое значение кроме 1 — ошибка configure/static_assert |
| `MCFRAME_MAX_PRIORITIES` | 8 (2..32) | уровней приоритета |
| `MCFRAME_MAX_TASKS` | 8 (1..32) | число отслеживаемых менеджером памяти задач (≤ `task::kMaxTasks = 32`) |
| `MCFRAME_META_BACKUP` | `AUTO` / `ON` / `OFF` | резервная копия метаданных OTA |
| `MCFRAME_32BIT` | OFF (только mock) | 32-битная host-сборка |
| `MCFRAME_SANITIZE` | OFF | ASan/UBSan для mock-тестов |
| `MCFRAME_FUZZ` | OFF | сборка libFuzzer-целей (Clang) |
| `MCFRAME_COVERAGE` | OFF | инструментация покрытия; порог 60% |
| `BUILD_TESTING` | ON | при OFF тестовые цели не создаются и не регистрируются |
| `MCFRAME_MBEDTLS` | авто (F4/G4 при сабмодуле) | TLS mbedTLS; `MCFRAME_MBEDTLS_INCLUDE_DIR`, `MCFRAME_MBEDTLS_LIBRARIES` — внешние каталоги/библиотеки |
| `MCFRAME_APP_SHELL` | OFF | shell по UART1 в `example` (только образ `flat`) |
| `MCFRAME_APP_MINIMAL` | авто (slot → ON, flat → OFF) | минимальный `example` без демонстраций; явное ON/OFF уважается, при ON приложению добавляется `-Oz` (только `example`) |
| `MCFRAME_RUST_APP` | OFF | Rust-приложение |
| `MCFRAME_LTO` | AUTO | LTO (уменьшает образ; AUTO включает LTO для Release/RelWithDebInfo/MinSizeRel и для F1/G4 в любом режиме, включая Debug — иначе загрузчик F1/G4 не влезает; F4 в Debug — OFF) |
| `MCFRAME_OVERRIDE_GLOBAL_ALLOCATOR` | OFF | глобальные `new`/`delete` → статическая куча (не с ASan) |
| `MCFRAME_STM32_DEEP_SLEEP` | OFF (только F1) | STOP-режим F1; RTC (LSE/LSI) настраивается и работает без него |
| `MCFRAME_FAULT_REPORT` | OFF на STM32, ON на остальных | отчёт об аварии/reset-причине (OFF экономит Flash) |
| `MCFRAME_FAULT_VERBOSE` | OFF | полный дамп регистров в отчёте об аварии (`MCFRAME_FAULT_VERBOSE=1` в `fault.cpp`) |
| `MCFRAME_RNDIS_RX_DEPTH` / `TX_DEPTH` | 4 / 4 | глубины очередей RNDIS |
| `MCFRAME_RNDIS_FACTORY_SOCKETS` | 4 | сокеты RNDIS-фабрики |
| `MCFRAME_TIME_SLICE_TICKS` | 0 | квант round-robin (0 — без) |
| `MCFRAME_LOG_ENTRIES` / `LOG_LEVEL` | 8 / 3 (STM32 slot — 1 / 0) | кольцо логов / порог (0 Error..3 Debug) |
| `MCFRAME_NVS_FLASH_SIZE` | по цели (F4 32K, G4 4K, F1 flat 2K) | размер области NVS; из него выводятся compile-макросы `MCFRAME_NVS_OFFSET`/`MCFRAME_NVS_SIZE` |
| `MCFRAME_NVS_VALUE_MAX` / `MCFRAME_NVS_MAX_KEYS` | 512 (1..4096) / 64 (1..1024) | лимиты значения/ключей NVS |

`rndis_lwip.hpp` — экспериментальная альтернатива с lwIP, в сборку не подключена; макрос `MCFRAME_RNDIS_LWIP_DHCP` задаётся вручную (CMake-опции для него нет). Рабочая RNDIS-фабрика — `RndisFactory`.

Макросы конфигурации (в заголовках, могут переопределяться toolchain'ом): `MCFRAME_TIMER_COUNT`, `MCFRAME_ALARM_COUNT`, `MCFRAME_HOOK_COUNT`; `MCFRAME_BOOT_VERIFY_HASH`, `MCFRAME_BOOT_REQUIRE_SIGNATURE`; `MCFRAME_FAULT_VERBOSE` (из одноимённой CMake-опции, по умолчанию 0), `MCFRAME_NVS_OFFSET`/`MCFRAME_NVS_SIZE` (выводятся из `MCFRAME_NVS_FLASH_SIZE` и раскладки), `MCFRAME_APP_MINIMAL` (example, 0/1). Ёмкости `MCFRAME_MAX_CORES`, `MCFRAME_MAX_PRIORITIES`, `MCFRAME_MAX_TASKS`, `MCFRAME_NVS_VALUE_MAX`, `MCFRAME_NVS_MAX_KEYS` задаются одноимёнными CMake-опциями (значения по умолчанию совпадают с `#ifndef` в заголовках). `MCFrame::MCFrame` — основная интерфейсная цель, `MCFrame::Tls` — TLS-зависимости (экспортируется при `MCFRAME_MBEDTLS=ON`); для линковки Rust вручную нужны `-Wl,--undefined=mc_log,mc_sleep_ms,mc_uptime_ms` (см. `rust/mcframe_app` и `src/os/rust/rust_bridge.hpp`). Проверка матрицы целей — `python3 tools/target_plan.py --check`; размеры — `tools/check_size.sh`; покрытие — `tools/coverage.sh`; прошивка C3 — `tools/mcflash.py` (+ тесты `tools/test_mcflash.py`).

## <a id="tests"></a>Тесты, CI и fuzz

- Host: `./build.sh mock Debug && ctest --test-dir .build/mock --output-on-failure` — наборы: ядро, IPC, память, таймеры, NVS, OTA/метаданные, boot, power, watchdog, net/W5500, RNDIS, MQTT/HTTP/DNS/SNTP, TLS, USB, littlefs, shell, RTC, Rust bridge, тесты платформы. Для новых изменений число растёт; ориентируйтесь на `ctest --test-dir .build/mock -N`.
- Fuzz (`MCFRAME_FUZZ=ON`, Clang/libFuzzer): цели `fuzz_http_url`, `fuzz_ota_payload` и расширяемый набор (OTA-декодер, DHCP/DNS/HTTP/MQTT/RNDIS/SNTP и др.); в CI каждая цель гоняется `-runs=2000` на корпусе. Сборка в `.build/fuzz/tests/fuzz/`.
- Coverage: `./tools/coverage.sh .build/coverage` (gcovr), минимум 60% в CI; coverage собирается без санитайзеров. Sanitizers: `-DMCFRAME_SANITIZE=ON` (mock, по умолчанию OFF; CI включает ASan/UBSan в `mock` Debug и `mock-32bit`; отдельной задачи `sanitizers` нет). 32-bit: `-DMCFRAME_32BIT=ON` (mock, multilib).
- CI (`.github/workflows/ci.yml`): `mock` Debug (ASan/UBSan)/Release; `mock-32bit`; матрица опций (`MCFRAME_META_BACKUP`, `MCFRAME_BOOT_SECURITY=signed`, `MCFRAME_OVERRIDE_GLOBAL_ALLOCATOR`, лимиты задач/приоритетов/NVS); `smp-rejected` (configure с `MCFRAME_MAX_CORES=2` и прямая компиляция `os_config.hpp` должны падать); `target_plan.py --check`; проверка `sdkconfig.defaults`; `BUILD_TESTING=OFF`; установка SDK с внешними потребителями `MCFrame::MCFrame` и `MCFrame::Tls`; `stm32` F1 flat/shell/slot + Debug slot с бюджетами 20K/52K; `stm32-phase2` F4/G4 phase2/phase3 (включая Debug и проверку LTO G4); signed boot F1/G4; сборка C3 в ESP-IDF 6.0.2 и проверки проекта; mcflash-тесты; Rust host+ARM; mbedTLS host/компиляция; fuzz-smoke; coverage.

## <a id="hil"></a>HIL

Автоматические тесты покрывают протоколы на mock-HAL; драйверы, радио и реальные тайминги проверяются на стенде. Зафиксированных результатов HIL в репозитории нет — отметьте пункты при проверке на железе.

- W5500: линк (`link_up`/`wait_link`), DHCP (`use_dhcp`), DNS/IP, TCP-сервер (listen/accept/`rearm`, `peer`), HTTP-клиент, обрыв/возврат кабеля, `irq_pending`.
- F4/G4 USB: дескрипторы, SET_ADDRESS/CONFIG/INTERFACE, CDC (echo/shell, line coding), DFU (DNLOAD/MANIFEST/GETSTATUS/UPLOAD), MSC (READ/WRITE/CSW, hotplug), composite CDC+DFU; G4 PMA/BCDR.
- C3 TLS: CA, HTTPS GET/MQTT, отказ при неверном CA/host, переподключение после потери Wi-Fi.
- RNDIS: DHCP/ARP/ICMP на хосте, control-запросы (INITIALIZE/QUERY/SET/RESET/filter), TCP через `RndisFactory` (включая FIN после данных), HTTP; `rndis_lwip` экспериментальный, в сборку не входит и HIL не покрывается.
- BLE: подключение, discovery, read/write, CCCD/notify, штатный провижининг; pairing (Mitm, passkey в serial-консоли) для провижининга реализован, bonding настраивается драйвером, но в приложении C3 выключен; произвольный GATT-сервер не поддерживается.
- SD/littlefs: `Card::init`, mount/format, чтение/запись/erase, потеря питания, общий SPI1 с W5500 (lock/CS).
- C3: `wifi` (маскированный пароль), `wifi scan`, сохранение пароля при `CONFIG_NVS_ENCRYPTION` (в sdkconfig.defaults включено), HTTPS-OTA (проверка сертификата, health-check 60 с, откат), BLE-провижининг с Mitm-pairing.
- F1/F4/G4 RTC и STOP: на F1 RTC работает без `MCFRAME_STM32_DEEP_SLEEP`, STOP с флагом просыпается по RTC wakeup, F4/G4 восстанавливают PLL/делители и время после STOP.
