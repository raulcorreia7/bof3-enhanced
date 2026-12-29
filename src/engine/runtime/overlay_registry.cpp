#include "sdk/runtime/overlay_registry.h"

#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "engine/core/memory/memory.h"
#include "engine/platform/os/os.h"
#include "sdk/runtime/images.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::size_t kImagesHeaderBytes = 8U;
constexpr std::size_t kImagesRecordBytes = 8U;
constexpr std::size_t kImagesExecOffset = 4U;

const OverlayRegistry* s_active_registry = nullptr;

std::vector<std::uint8_t> CaptureInitialMutable(std::span<const StateRegion> regions)
{
    std::size_t total = 0U;
    for (const StateRegion& region : regions)
    {
        if (region.ResolvedPtr() != nullptr)
        {
            total += region.ResolvedSize();
        }
    }
    std::vector<std::uint8_t> out;
    if (total == 0U)
    {
        return out;
    }
    out.reserve(total);
    for (const StateRegion& region : regions)
    {
        const std::size_t rsize = region.ResolvedSize();
        const auto* bytes = static_cast<const std::uint8_t*>(region.ResolvedPtr());
        if (bytes != nullptr && rsize > 0U)
        {
            out.insert(out.end(), bytes, bytes + rsize);
        }
    }
    return out;
}

void RestoreInitialMutable(std::span<const StateRegion> regions,
                           std::span<const std::uint8_t> snapshot)
{
    if (snapshot.empty())
    {
        return;
    }
    std::size_t off = 0U;
    for (const StateRegion& region : regions)
    {
        void* const dst = region.ResolvedPtr();
        const std::size_t rsize = region.ResolvedSize();
        if (dst != nullptr && rsize > 0U)
        {
            core::memory::MemoryCopy(dst, snapshot.data() + off, rsize);
            off += rsize;
        }
    }
}

void ApplyImageBindings(const ProgramImage& image)
{
    for (const ImageFunction& f : image.functions)
    {
        if (f.import_slot != nullptr)
        {
            *f.import_slot = f.ResolvedNative();
        }
    }
    for (const OverlayDataBinding& binding : image.data_bindings)
    {
        const void* src = binding.ResolvedSrc();
        const std::size_t size = binding.ResolvedSize();
        if (binding.dest != nullptr && src != nullptr && size > 0U)
        {
            core::memory::MemoryCopy(binding.dest, src, size);
        }
    }
}

} // namespace

OverlayRegistry::OverlayRegistry(std::span<const ProgramImage> images)
    : m_images(images.begin(), images.end()), m_initial_mutable(m_images.size()),
      m_prev_active(s_active_registry)
{
    s_active_registry = this;
    m_installed.reserve(m_images.size());
    for (std::size_t i = 0; i < m_images.size(); ++i)
    {
        const ProgramImage& image = m_images[i];
        m_initial_mutable[i] = CaptureInitialMutable(image.mutable_regions);
        for (const ImageFunction& f : image.functions)
        {
            m_by_address.emplace_back(&f, &image);
        }
    }
    std::ranges::sort(m_by_address, {}, [](const auto& entry) { return entry.first->address; });
}

OverlayRegistry::~OverlayRegistry()
{
    if (s_active_registry == this)
    {
        s_active_registry = m_prev_active;
    }
}

const OverlayRegistry* OverlayRegistry::Active() noexcept
{
    return s_active_registry;
}

std::string OverlayRegistry::FormatUnboundCall(std::uint32_t address, const char* name) const
{
    std::string loaded;
    for (const ProgramImage* image : m_installed)
    {
        if (!loaded.empty())
        {
            loaded += ", ";
        }
        loaded += (image != nullptr && image->name != nullptr) ? image->name : "<unnamed>";
    }
    if (loaded.empty())
    {
        loaded = "none";
    }
    const char* sym = (name != nullptr && name[0] != '\0') ? name : "<unknown>";
    return std::format("unbound overlay call to {} (0x{:08X}); loaded images: [{}]", sym, address,
                       loaded);
}

std::string FormatUnboundCall(const OverlayRegistry* registry, std::uint32_t address,
                              const char* name)
{
    if (registry != nullptr)
    {
        return registry->FormatUnboundCall(address, name);
    }
    const char* sym = (name != nullptr && name[0] != '\0') ? name : "<unknown>";
    return std::format("unbound overlay call to {} (0x{:08X}); loaded images: [none]", sym,
                       address);
}

std::optional<std::uint32_t> OverlayRegistry::ImageIndex(const ProgramImage& image) const
{
    if (m_images.empty())
    {
        return std::nullopt;
    }
    const ProgramImage* base = m_images.data();
    const ProgramImage* target = &image;
    if (target < base || target >= base + m_images.size())
    {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(target - base);
}

void OverlayRegistry::SetIdentity(std::size_t index, std::uint32_t destination,
                                  std::uint32_t first_word)
{
    if (index < m_images.size())
    {
        m_images[index].destination = destination;
        m_images[index].first_word = first_word;
    }
}

void OverlayRegistry::SetEmiKey(std::size_t index, std::int32_t emi_slot, std::int32_t emi_entry)
{
    if (index < m_images.size())
    {
        m_images[index].emi_key = {.emi_slot = emi_slot, .emi_entry = emi_entry};
    }
}

const ProgramImage* OverlayRegistry::Find(std::uint32_t destination, std::uint32_t first_word) const
{
    if (first_word == 0)
    {
        return nullptr;
    }
    return FindImage(
        [&](const ProgramImage& image)
        {
            return image.IsActivatable() && image.destination == destination &&
                   image.first_word == first_word;
        });
}

const ProgramImage* OverlayRegistry::FindByEmi(std::int32_t emi_slot, std::int32_t emi_entry) const
{
    const EmiModuleKey key{.emi_slot = emi_slot, .emi_entry = emi_entry};
    if (!key.Valid())
    {
        return nullptr;
    }
    for (const auto& entry : m_emi_overrides)
    {
        if (entry->key == key && entry->image.IsActivatable())
        {
            return &entry->image;
        }
    }
    return FindImage([&](const ProgramImage& image)
                     { return image.IsActivatable() && image.emi_key == key; });
}

void OverlayRegistry::RegisterEmiOverride(std::int32_t emi_slot, std::int32_t emi_entry,
                                          ProgramImage override_image)
{
    const EmiModuleKey key{.emi_slot = emi_slot, .emi_entry = emi_entry};
    if (!key.Valid())
    {
        return;
    }
    override_image.emi_key = key;
    std::vector<std::uint8_t> initial = CaptureInitialMutable(override_image.mutable_regions);
    for (const auto& entry : m_emi_overrides)
    {
        if (entry->key == key)
        {
            if (IsInstalled(entry->image))
            {
                Forget(entry->image);
            }
            entry->image = override_image;
            entry->initial_mutable = std::move(initial);
            return;
        }
    }
    m_emi_overrides.push_back(std::make_unique<EmiOverrideEntry>(EmiOverrideEntry{
        .key = key,
        .image = override_image,
        .initial_mutable = std::move(initial),
    }));
}

bool OverlayRegistry::UnregisterEmiOverride(std::int32_t emi_slot, std::int32_t emi_entry)
{
    const EmiModuleKey key{.emi_slot = emi_slot, .emi_entry = emi_entry};
    for (auto it = m_emi_overrides.begin(); it != m_emi_overrides.end(); ++it)
    {
        if ((*it)->key == key)
        {
            if (IsInstalled((*it)->image))
            {
                Forget((*it)->image);
            }
            m_emi_overrides.erase(it);
            return true;
        }
    }
    return false;
}

const OverlayRegistry::EmiOverrideEntry*
OverlayRegistry::FindOverrideEntry(const ProgramImage& image) const noexcept
{
    for (const auto& entry : m_emi_overrides)
    {
        if (&entry->image == &image)
        {
            return entry.get();
        }
    }
    return nullptr;
}

const ProgramImage* OverlayRegistry::FindProgram(std::uint32_t first_word,
                                                 std::uint32_t entry) const
{
    return FindImage(
        [&](const ProgramImage& image)
        {
            return image.first_word == first_word &&
                   std::ranges::any_of(image.functions,
                                       [&](const ImageFunction& f) { return f.address == entry; });
        });
}

const ProgramImage* OverlayRegistry::Named(const char* name) const
{
    if (name == nullptr)
    {
        return nullptr;
    }
    const std::string_view target(name);
    return FindImage([&](const ProgramImage& image)
                     { return image.name != nullptr && std::string_view(image.name) == target; });
}

void OverlayRegistry::Activate(const ProgramImage& image, bool reset_mutable)
{
    if (IsInstalled(image))
    {
        return;
    }
    if (const auto idx = ImageIndex(image); idx.has_value())
    {
        if (reset_mutable)
        {
            RestoreInitialMutable(image.mutable_regions, m_initial_mutable[*idx]);
        }
        if (m_slot_hooks.on_activate != nullptr)
        {
            m_slot_hooks.on_activate(*idx, reset_mutable);
        }
    }
    else if (const EmiOverrideEntry* ov = FindOverrideEntry(image); ov != nullptr && reset_mutable)
    {
        RestoreInitialMutable(image.mutable_regions, ov->initial_mutable);
    }
    ApplyImageBindings(image);
    m_installed.push_back(&image);
}

void OverlayRegistry::ForgetOverlapping(std::uint32_t begin, std::uint32_t end)
{
    for (std::size_t i = m_installed.size(); i > 0U; --i)
    {
        const ProgramImage* const image = m_installed[i - 1U];
        if (image->is_resident)
        {
            continue;
        }
        const bool overlaps_code =
            image->HasCodeRange() && begin < image->code_end && image->code_begin < end;
        const bool overlaps_data = !image->HasCodeRange() && !image->data_bindings.empty() &&
                                   image->destination >= begin && image->destination < end;
        if (overlaps_code || overlaps_data)
        {
            Forget(*image);
        }
    }
}

void OverlayRegistry::ForgetAll()
{
    while (!m_installed.empty())
    {
        Forget(*m_installed.back());
    }
    if (m_slot_hooks.on_forget_all != nullptr)
    {
        m_slot_hooks.on_forget_all();
    }
}

std::vector<std::uint8_t> OverlayRegistry::SerializeImagesChunk() const
{
    std::vector<std::uint8_t> out;
    SerializeImagesChunk(out);
    return out;
}

void OverlayRegistry::SerializeImagesChunk(std::vector<std::uint8_t>& out) const
{
    out.clear();
    std::uint32_t registered_count = 0U;
    for (const ProgramImage* image : m_installed)
    {
        if (ImageIndex(*image).has_value())
        {
            ++registered_count;
        }
    }
    out.reserve(kImagesHeaderBytes +
                (static_cast<std::size_t>(registered_count) * kImagesRecordBytes));
    core::endian::AppendLe<std::uint32_t>(out, registered_count);
    core::endian::AppendLe<std::uint32_t>(out, m_active_exec_image.value_or(kNoExecImage));
    for (const ProgramImage* image : m_installed)
    {
        const auto index = ImageIndex(*image);
        if (!index.has_value())
        {
            continue;
        }
        core::endian::AppendLe<std::uint32_t>(out, *index);
        core::endian::AppendLe<std::uint32_t>(out, image->first_word);
    }
}

bool OverlayRegistry::ValidateImagesChunk(std::span<const std::uint8_t> data,
                                          std::vector<InstalledImageRecord>& out_records) const
{
    out_records.clear();
    if (data.size() < kImagesHeaderBytes)
    {
        return false;
    }
    const std::uint32_t count = core::endian::ReadLe32(data.data());
    const std::uint32_t exec_index = core::endian::ReadLe32(data.data() + kImagesExecOffset);
    if (exec_index != kNoExecImage || count > m_images.size())
    {
        return false;
    }
    if (data.size() != kImagesHeaderBytes + (static_cast<std::size_t>(count) * kImagesRecordBytes))
    {
        return false;
    }

    std::vector<bool> seen(m_images.size(), false);
    out_records.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const std::size_t offset =
            kImagesHeaderBytes + (static_cast<std::size_t>(i) * kImagesRecordBytes);
        const std::uint32_t index = core::endian::ReadLe32(data.data() + offset);
        const std::uint32_t first_word =
            core::endian::ReadLe32(data.data() + offset + kImagesExecOffset);
        if (index >= m_images.size() || seen[index])
        {
            out_records.clear();
            return false;
        }
        const std::uint32_t expected_word = m_images[index].first_word;
        if (expected_word != 0U && first_word != 0U && expected_word != first_word)
        {
            out_records.clear();
            return false;
        }
        seen[index] = true;
        out_records.push_back(InstalledImageRecord{.index = index, .first_word = first_word});
    }
    return true;
}

void OverlayRegistry::RestoreInstalledImages(std::span<const InstalledImageRecord> records)
{
    ForgetAll();
    for (const InstalledImageRecord& record : records)
    {
        if (record.index >= m_images.size())
        {
            continue;
        }
        Activate(m_images[record.index], false);
    }
    if (m_after_restore != nullptr)
    {
        m_after_restore();
    }
}

const ImageFunction* OverlayRegistry::FunctionAt(std::uint32_t address) const
{
    const auto [first, last] = std::ranges::equal_range(
        m_by_address, address, {}, [](const auto& entry) { return entry.first->address; });
    for (const auto& [function, image] : std::ranges::subrange(first, last))
    {
        if (IsInstalled(*image))
        {
            return function;
        }
    }
    return first == last ? nullptr : first->first;
}

const ImageFunction* OverlayRegistry::InstalledFunctionCovering(std::uint32_t address,
                                                                const ProgramImage** image) const
{
    for (const ProgramImage* candidate : m_installed)
    {
        for (const ImageFunction& f : candidate->functions)
        {
            if (address - f.address < f.size)
            {
                if (image != nullptr)
                {
                    *image = candidate;
                }
                return &f;
            }
        }
    }
    return nullptr;
}

bool OverlayRegistry::IsInstalled(const ProgramImage& image) const
{
    return std::ranges::find(m_installed, &image) != m_installed.end();
}

std::vector<const ImageFunction*> OverlayRegistry::MissingBodies() const
{
    std::vector<const ImageFunction*> missing;
    for (const auto& [function, image] : m_by_address)
    {
        if (!function->HasBody())
        {
            missing.push_back(function);
        }
    }
    return missing;
}

void OverlayRegistry::Forget(const ProgramImage& image)
{
    if (m_slot_hooks.on_forget != nullptr)
    {
        if (const auto idx = ImageIndex(image); idx.has_value())
        {
            m_slot_hooks.on_forget(*idx);
        }
    }
    for (const ImageFunction& f : image.functions)
    {
        if (f.import_slot != nullptr && *f.import_slot == f.ResolvedNative())
        {
            *f.import_slot = nullptr;
        }
    }
    std::erase(m_installed, &image);
}

} // namespace runtime

// NOLINTBEGIN(readability-identifier-naming)
extern "C" [[noreturn]] void machine_unbound_call(std::uint32_t address, const char* name)
{
    core::Log::Error("game", "{}",
                     runtime::FormatUnboundCall(runtime::OverlayRegistry::Active(), address, name));
    core::Log::Flush();
    std::abort();
}

// NOLINTEND(readability-identifier-naming)
