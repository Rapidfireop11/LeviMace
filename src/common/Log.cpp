#include "common/Log.hpp"

#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <string>

namespace levimace {
namespace {

constexpr const char *kTag = "LeviMace";
constexpr long kMaxFileBytes = 512 * 1024;

std::mutex gMutex;
FILE *gFile = nullptr;
std::string gPath;

void writeLine(int priority, const char *level, const char *message) {
  __android_log_print(priority, kTag, "%s", message);

  std::lock_guard<std::mutex> lock(gMutex);
  if (!gFile)
    return;

  const auto now = std::chrono::system_clock::now();
  const auto seconds =
      std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
  std::fprintf(gFile, "[%lld] %s %s\n", static_cast<long long>(seconds), level, message);

  if (std::ftell(gFile) > kMaxFileBytes) {
    std::fclose(gFile);
    gFile = nullptr;
    const std::string rotated = gPath + ".1";
    std::remove(rotated.c_str());
    std::rename(gPath.c_str(), rotated.c_str());
    gFile = std::fopen(gPath.c_str(), "a");
  }
}

} // namespace

void Log::emit(int priority, const char *level, const std::string &message) {
  writeLine(priority, level, message.c_str());
}

void Log::raw(int priority, std::string_view text) {
  const char *level = "I";
  if (priority == ANDROID_LOG_ERROR)
    level = "E";
  else if (priority == ANDROID_LOG_WARN)
    level = "W";
  else if (priority == ANDROID_LOG_DEBUG)
    level = "D";
  writeLine(priority, level, std::string(text).c_str());
}

void Log::attachFile(std::string_view path) {
  std::lock_guard<std::mutex> lock(gMutex);
  if (gFile)
    std::fclose(gFile);
  gPath.assign(path);
  gFile = std::fopen(gPath.c_str(), "a");
}

void Log::detachFile() {
  std::lock_guard<std::mutex> lock(gMutex);
  if (gFile) {
    std::fclose(gFile);
    gFile = nullptr;
  }
}

} // namespace levimace
