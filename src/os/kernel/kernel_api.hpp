// Публичный контракт ядра MCFrame. Приложение включает только этот заголовок,
// а не backend-заголовки напрямую.
#pragma once

#ifndef MCFRAME_KERNEL_MCFRAME
  #if defined(MCFRAME_KERNEL_FREERTOS)
    #define MCFRAME_KERNEL_FREERTOS 1
  #else
    #define MCFRAME_KERNEL_MCFRAME 1
  #endif
#endif

#if defined(MCFRAME_KERNEL_FREERTOS)
  #include "backend_freertos/api.hpp"
#else
  #include "backend_mcframe/api.hpp"
#endif
