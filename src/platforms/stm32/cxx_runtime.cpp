// platforms/stm32/cxx_runtime.cpp
// Минимальный C++ runtime: без __dso_handle линковка с newlib/libgcc падает на
// hidden symbol, а статические деструкторы на устройстве всё равно не вызываются.
extern "C" __attribute__((weak)) void* __dso_handle = nullptr;
