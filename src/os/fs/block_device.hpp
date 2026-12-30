#pragma once

#include "../common.hpp"

namespace embed::fs {

class BlockDevice {
public:
    virtual ~BlockDevice() = default;
    virtual uint32_t block_count() const noexcept = 0;
    virtual uint32_t block_size() const noexcept = 0;
    virtual Status read(uint32_t lba, void* data, uint32_t count) noexcept = 0;
    virtual Status write(uint32_t lba, const void* data, uint32_t count) noexcept = 0;
    /// Стереть блоки. По умолчанию NotSupported. Файловые системы (LittleFs)
    /// НЕ подменяют стирание перезаписью 0xFF: на NOR это порча, поэтому
    /// носитель для LittleFs обязан реализовать erase() (SD/RAM — тоже).
    virtual Status erase(uint32_t, uint32_t) noexcept { return Status::NotSupported; }
    virtual Status sync() noexcept { return Status::Ok; }
    virtual bool present() const noexcept { return true; }
};

}
