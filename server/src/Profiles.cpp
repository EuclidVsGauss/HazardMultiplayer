#include "Profiles.hpp"

#include <cctype>
#include <cstdio>
#include <random>
#include <sys/stat.h>
#include "hznet/Messages.hpp"

namespace hzserver {

static constexpr uint32_t kProfileMagic = 0x46505a48; // "HZPF"
static constexpr uint32_t kProfileVersion = 2; // 1: one party per name
static constexpr uint32_t kWorldMagic = 0x57575a48; // "HZWW"

// Salted FNV-1a, iterated. Keeps casual readers of the save directory from seeing passwords; it is not a
// substitute for real password hashing if the server is exposed publicly.
static uint64_t hashPassword(uint64_t salt, const std::string& password) {
  uint64_t h = 0xcbf29ce484222325ull ^ salt;
  for (int round = 0; round < 4096; round++) {
    for (char c : password) {
      h ^= (uint8_t)c;
      h *= 0x100000001b3ull;
    }
    h ^= (uint64_t)round;
    h *= 0x100000001b3ull;
  }
  return h;
}

void Profile::setPassword(const std::string& password) {
  std::random_device rd;
  passwordSalt = ((uint64_t)rd() << 32) ^ rd();
  passwordHash = hashPassword(passwordSalt, password);
}

bool Profile::checkPassword(const std::string& password) const { return hashPassword(passwordSalt, password) == passwordHash; }

bool ProfileStore::init(std::string& error) {
  mkdir(dir_.c_str(), 0755);
  struct stat st;
  if (stat(dir_.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
    error = "cannot create save directory " + dir_;
    return false;
  }
  return true;
}

std::string ProfileStore::pathFor(const std::string& name) const {
  // Names are [A-Za-z0-9_-] (validated on login); store them case-insensitively.
  std::string lower;
  for (char c : name) {
    lower += (char)tolower((unsigned char)c);
  }
  return dir_ + "/" + lower + ".profile";
}

static bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) {
    return false;
  }
  uint8_t buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
    out.insert(out.end(), buf, buf + n);
  }
  fclose(f);
  return true;
}

static bool writeFileAtomic(const std::string& path, const std::vector<uint8_t>& data) {
  std::string tmp = path + ".tmp";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (f == nullptr) {
    return false;
  }
  bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
  ok = (fclose(f) == 0) && ok;
  return ok && rename(tmp.c_str(), path.c_str()) == 0;
}

bool ProfileStore::exists(const std::string& name) const {
  struct stat st;
  return stat(pathFor(name).c_str(), &st) == 0;
}

static void readTeam(hznet::Reader& r, Team& t) {
  t.scene = r.str();
  t.x = r.i32();
  t.y = r.i32();
  t.snapshot = r.blob();
  t.respawnScene = r.str();
  t.respawnX = r.i32();
  t.respawnY = r.i32();
}

bool ProfileStore::load(const std::string& name, Profile& p) const {
  std::vector<uint8_t> data;
  if (!readFile(pathFor(name), data)) {
    return false;
  }
  hznet::Reader r(data);
  if (r.u32() != kProfileMagic) {
    return false;
  }
  uint32_t version = r.u32();
  p.name = r.str();
  p.passwordSalt = r.u64();
  p.passwordHash = r.u64();
  p.teams.clear();
  if (version == 1) {
    // A version-1 profile held exactly one party: it becomes the account's first team.
    Team t;
    readTeam(r, t);
    p.teams.push_back(t);
  }
  else if (version == kProfileVersion) {
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && i < hznet::kMaxTeams && r.ok(); i++) {
      Team t;
      readTeam(r, t);
      t.lastPlayedUnix = r.u64();
      p.teams.push_back(t);
    }
  }
  else {
    return false;
  }
  return r.ok();
}

bool ProfileStore::save(const Profile& p) const {
  hznet::Writer w;
  w.u32(kProfileMagic);
  w.u32(kProfileVersion);
  w.str(p.name);
  w.u64(p.passwordSalt);
  w.u64(p.passwordHash);
  w.u32((uint32_t)p.teams.size());
  for (const Team& t : p.teams) {
    w.str(t.scene);
    w.i32(t.x);
    w.i32(t.y);
    w.blob(t.snapshot);
    w.str(t.respawnScene);
    w.i32(t.respawnX);
    w.i32(t.respawnY);
    w.u64(t.lastPlayedUnix);
  }
  return writeFileAtomic(pathFor(p.name), w.bytes);
}

bool ProfileStore::loadWorldFlags(std::vector<int32_t>& flags) const {
  std::vector<uint8_t> data;
  if (!readFile(dir_ + "/world.flags", data)) {
    return false;
  }
  hznet::Reader r(data);
  if (r.u32() != kWorldMagic) {
    return false;
  }
  uint32_t n = r.u32();
  if (n != 2048) {
    return false;
  }
  flags.resize(n);
  for (uint32_t i = 0; i < n; i++) {
    flags[i] = r.i32();
  }
  return r.ok();
}

bool ProfileStore::saveWorldFlags(const std::vector<int32_t>& flags) const {
  hznet::Writer w;
  w.u32(kWorldMagic);
  w.u32((uint32_t)flags.size());
  for (int32_t v : flags) {
    w.i32(v);
  }
  return writeFileAtomic(dir_ + "/world.flags", w.bytes);
}

} // namespace hzserver
