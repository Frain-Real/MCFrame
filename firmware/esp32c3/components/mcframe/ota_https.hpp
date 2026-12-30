// ESP32-C3 HTTPS OTA: callback-based progress/errors so it can run in a worker task.
#pragma once

#include <cstdint>

using OtaProgressCallback = void (*)(void* ctx, uint32_t read_bytes, uint32_t total_bytes);
using OtaErrorCallback = void (*)(void* ctx, const char* message);

/// Скачивает и проверяет образ, переключает загрузочный раздел.
/// Не перезагружает плату: это делает вызывающий код после возврата true.
/// При ошибке вызывает on_error с короткой причиной и возвращает false.
extern "C" bool mcframe_c3_ota_https(const char* url, OtaProgressCallback on_progress,
                                     OtaErrorCallback on_error, void* ctx);
