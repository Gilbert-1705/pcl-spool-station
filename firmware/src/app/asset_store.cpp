#include "app/asset_store.hpp"

#include <LittleFS.h>
#include <sys/stat.h>

namespace pss {
namespace {

constexpr const char* kMount = "/assets";

// Files are at most this big; the extension refuses larger ones as well.
constexpr std::size_t kMaxFile = 64 * 1024;

bool safeName(const std::string& kind, const std::string& id) {
  if (kind != "lang" && kind != "skin") return false;
  if (id.empty() || id.size() > 32) return false;
  for (const char c : id) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

std::string pathOf(const std::string& kind, const std::string& id, const char* ext) {
  return "/" + kind + "/" + id + ext;
}

bool readFile(const std::string& path, std::string& out) {
  // A file that is not there yet is normal (first start). LittleFS.exists()
  // and open() both log that as an error, stat() on the mount point does not.
  struct stat st {};
  if (::stat((std::string(kMount) + path).c_str(), &st) != 0) return false;
  File f = LittleFS.open(path.c_str(), "r");
  if (!f) return false;
  const std::size_t size = f.size();
  if (size > kMaxFile) {
    f.close();
    return false;
  }
  out.resize(size);
  const std::size_t got = f.read(reinterpret_cast<std::uint8_t*>(&out[0]), size);
  f.close();
  return got == size;
}

bool writeFile(const std::string& path, const std::string& data) {
  File f = LittleFS.open(path.c_str(), "w");
  if (!f) return false;
  const std::size_t put = f.write(reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
  f.close();
  return put == data.size();
}

}  // namespace

bool FlashAssets::begin() {
  mounted_ = LittleFS.begin(true, kMount, 4, "spiffs");
  if (mounted_) {
    if (!LittleFS.exists("/lang")) LittleFS.mkdir("/lang");
    if (!LittleFS.exists("/skin")) LittleFS.mkdir("/skin");
  }
  return mounted_;
}

bool FlashAssets::load(const std::string& kind, const std::string& id, std::string& rev, std::string& data) {
  if (!mounted_ || !safeName(kind, id)) return false;
  return readFile(pathOf(kind, id, ".rev"), rev) && readFile(pathOf(kind, id, ".json"), data);
}

bool FlashAssets::save(const std::string& kind, const std::string& id, const std::string& rev,
                       const std::string& data) {
  if (!mounted_ || !safeName(kind, id) || data.size() > kMaxFile) return false;
  // The rev goes last: a file cut short by a power loss has no rev and is
  // loaded again.
  LittleFS.remove(pathOf(kind, id, ".rev").c_str());
  return writeFile(pathOf(kind, id, ".json"), data) && writeFile(pathOf(kind, id, ".rev"), rev);
}

void FlashAssets::remove(const std::string& kind, const std::string& id) {
  if (!mounted_ || !safeName(kind, id)) return;
  LittleFS.remove(pathOf(kind, id, ".rev").c_str());
  LittleFS.remove(pathOf(kind, id, ".json").c_str());
}

}  // namespace pss
