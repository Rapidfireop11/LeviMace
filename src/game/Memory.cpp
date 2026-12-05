#include "game/Memory.hpp"

#include <dlfcn.h>
#include <link.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace levimace::mem {
namespace {

struct Mapping {
  std::uintptr_t start{};
  std::uintptr_t end{};
  bool readable{};
  bool executable{};
};

std::vector<Mapping> gMappings;
std::mutex gMutex;
bool gLoaded = false;

// /proc/self/maps is authoritative for "may I touch this address?" and it is
// cheap enough to parse once per process start.  We deliberately do not rely
// on a fixed address window: the game library can be mapped well above the
// usual 0x6e0000000000 range on newer Android releases.
void parseMaps() {
  gMappings.clear();
  FILE *f = std::fopen("/proc/self/maps", "r");
  if (!f) {
    gLoaded = true;
    return;
  }

  char line[512];
  while (std::fgets(line, sizeof(line), f)) {
    unsigned long start = 0;
    unsigned long end = 0;
    char perms[8] = {};
    if (std::sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3)
      continue;

    Mapping m;
    m.start = start;
    m.end = end;
    m.readable = perms[0] == 'r';
    m.executable = perms[2] == 'x';
    gMappings.push_back(m);
  }
  std::fclose(f);

  std::sort(gMappings.begin(), gMappings.end(),
            [](const Mapping &a, const Mapping &b) { return a.start < b.start; });
  gLoaded = true;
}

const std::vector<Mapping> &mappings() {
  std::lock_guard<std::mutex> lock(gMutex);
  if (!gLoaded)
    parseMaps();
  return gMappings;
}

const Mapping *find(std::uintptr_t address) {
  const auto &all = mappings();
  auto it = std::upper_bound(
      all.begin(), all.end(), address,
      [](std::uintptr_t value, const Mapping &m) { return value < m.start; });
  if (it == all.begin())
    return nullptr;
  --it;
  if (address < it->start || address >= it->end)
    return nullptr;
  return &*it;
}

std::uintptr_t gModuleBase = 0;
std::uintptr_t gModuleSize = 0;

} // namespace

std::size_t EngineRange::count() const {
  if (!begin || !end || stride == 0)
    return 0;
  const auto b = untag(begin);
  const auto e = untag(end);
  if (e <= b)
    return 0;
  const auto bytes = e - b;
  // A vector in the engine never has more entries than a generous bound; a
  // count in the millions means we read a corrupted/aliased range.
  constexpr std::uintptr_t kMaxEntries = 4096;
  const auto raw = bytes / stride;
  return std::min<std::uintptr_t>(raw, kMaxEntries);
}

bool refreshMaps() {
  std::lock_guard<std::mutex> lock(gMutex);
  parseMaps();

  gModuleBase = 0;
  gModuleSize = 0;

  // Find the load address of the game library.  dl_iterate_phdr gives us the
  // honest base (mapping-start aligned) which is what rva arithmetic expects.
  struct Ctx {
    std::uintptr_t base;
    std::uintptr_t size;
  } ctx{0, 0};

  dl_iterate_phdr(
      [](struct dl_phdr_info *info, size_t, void *data) -> int {
        auto *out = static_cast<Ctx *>(data);
        const char *name = info->dlpi_name ? info->dlpi_name : "";
        if (!std::strstr(name, "libminecraftpe.so"))
          return 0;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
          const auto &ph = info->dlpi_phdr[i];
          if (ph.p_type != PT_LOAD)
            continue;
          const auto segStart = static_cast<std::uintptr_t>(info->dlpi_addr + ph.p_vaddr);
          const auto segEnd = segStart + ph.p_memsz;
          if (out->base == 0 || segStart < out->base)
            out->base = segStart;
          out->size = std::max(out->size, segEnd - (out->base ? out->base : segStart));
        }
        return 1; // stop
      },
      &ctx);

  gModuleBase = ctx.base;
  gModuleSize = ctx.size;
  return gModuleBase != 0;
}

bool readable(const void *p, std::size_t size) {
  const auto address = untag(p);
  if (address == 0)
    return false;
  const Mapping *m = find(address);
  if (!m || !m->readable)
    return false;
  if (size == 0)
    return true;
  // Cross a mapping boundary?  Then all of it is not readable.
  return address + size - 1 < m->end;
}

bool executable(const void *p) {
  const auto address = untag(p);
  if (address == 0)
    return false;
  const Mapping *m = find(address);
  return m && m->executable && m->readable;
}

bool plausibleObject(const void *p) {
  if (!p)
    return false;
  const auto raw = reinterpret_cast<std::uintptr_t>(p);
  const auto tag = raw >> 56;
  // 0x00 = untagged, 0xb4 / 0xb5 = the tag values the Android allocator emits.
  if (tag != 0x00 && tag != 0xb4 && tag != 0xb5)
    return false;
  return readable(p, sizeof(void *));
}

const void *readPtr(const void *object, std::size_t offset) {
  if (!object)
    return nullptr;
  const void *slot = static_cast<const char *>(object) + offset;
  if (!readable(slot, sizeof(void *)))
    return nullptr;
  const void *value = nullptr;
  __builtin_memcpy(&value, slot, sizeof(value));
  return plausibleObject(value) ? value : nullptr;
}

EngineRange readRange(const void *object, std::size_t beginOffset,
                      std::size_t endOffset, std::size_t stride) {
  EngineRange range;
  range.stride = stride;
  if (!object)
    return range;

  const void *begin = nullptr;
  const void *end = nullptr;
  __builtin_memcpy(&begin, static_cast<const char *>(object) + beginOffset, sizeof(begin));
  __builtin_memcpy(&end, static_cast<const char *>(object) + endOffset, sizeof(end));

  const auto b = untag(begin);
  const auto e = untag(end);
  if (b == 0 || e == 0 || e <= b)
    return range;
  if (!readable(reinterpret_cast<const void *>(b), stride))
    return range;
  if (!readable(reinterpret_cast<const void *>(e - stride), stride))
    return range;

  range.begin = reinterpret_cast<const void *>(b);
  range.end = reinterpret_cast<const void *>(e);
  return range;
}

ModuleInfo minecraftModule() {
  if (!gLoaded)
    refreshMaps();
  ModuleInfo info;
  info.base = gModuleBase;
  info.size = gModuleSize;
  return info;
}

std::uintptr_t toRva(std::uintptr_t address) {
  const auto module = minecraftModule();
  const auto clean = untag(reinterpret_cast<const void *>(address));
  if (!module.present() || clean < module.base)
    return 0;
  return clean - module.base;
}

} // namespace levimace::mem
