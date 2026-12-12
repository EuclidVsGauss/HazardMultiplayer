// Server-side persistence: one profile file per player name and one file with the world flags.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hzserver {

// One party of an account: what the load screen lists.
struct Team {
  // Where the party is and what it carries (PlayerSnapshot, see common/src/PlayerSnapshot.hpp).
  std::string scene;
  int32_t x = 0;
  int32_t y = 0;
  std::vector<uint8_t> snapshot;
  // Where the party is revived after it was wiped out.
  std::string respawnScene;
  int32_t respawnX = 0;
  int32_t respawnY = 0;
  uint64_t lastPlayedUnix = 0;
};

// An account: a name, a password and up to hznet::kMaxTeams teams.
struct Profile {
  std::string name;
  uint64_t passwordSalt = 0;
  uint64_t passwordHash = 0;
  std::vector<Team> teams;

  void setPassword(const std::string& password);
  bool checkPassword(const std::string& password) const;
};

class ProfileStore {
public:
  explicit ProfileStore(std::string dir) : dir_(std::move(dir)) {}
  bool init(std::string& error);

  bool exists(const std::string& name) const;
  bool load(const std::string& name, Profile& out) const;
  bool save(const Profile& p) const;

  bool loadWorldFlags(std::vector<int32_t>& flags) const;
  bool saveWorldFlags(const std::vector<int32_t>& flags) const;

private:
  std::string pathFor(const std::string& name) const;
  std::string dir_;
};

} // namespace hzserver
