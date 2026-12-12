// A player's party outside of any scene: what the server stores for a team and what a PlayerJoin
// command carries. The character records are the engine's own save-game records (CharacterDetails),
// so a single-player save converts directly; each also says where that character waits.
//
// Wire layout (little-endian):
//   u32 magic 'HZPS'   u32 version (2; version 1 had no locations)
//   u32 gold           InventoryItemStruct[32]
//   u32 count          count x { CharacterDetails  char scene[24]  i32 x  i32 y }
//   partyFlag 1..10: in the team, 11..20: benched. An empty scene means "where the party joins".
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "MpEngineHeaders.hpp"

namespace mp {

struct PlayerSnapshot {
  static constexpr uint32_t kMagic = 0x53505a48; // "HZPS"
  static constexpr uint32_t kVersion = 2;

  struct Character {
    CharacterDetails d;
    char scene[24];
    int32_t x;
    int32_t y;
    Character() {
      memset(&d, 0, sizeof(d));
      memset(scene, 0, sizeof(scene));
      x = y = 0;
    }
    std::string sceneName() const { return std::string(scene, strnlen(scene, sizeof(scene))); }
    void setScene(const std::string& name) {
      memset(scene, 0, sizeof(scene));
      strncpy(scene, name.c_str(), sizeof(scene) - 1);
    }
    int32_t characterId() const { return d.partyFlag - (d.partyFlag < 11 ? 1 : 11); }
  };

  uint32_t gold = 0;
  InventoryItemStruct inventory[32];
  std::vector<Character> characters;

  PlayerSnapshot() { memset(inventory, 0, sizeof(inventory)); }

  std::vector<uint8_t> encode() const {
    std::vector<uint8_t> out;
    auto put32 = [&](uint32_t v) {
      for (int i = 0; i < 4; i++) {
        out.push_back((uint8_t)(v >> (8 * i)));
      }
    };
    auto putRaw = [&](const void* p, size_t n) {
      const uint8_t* b = (const uint8_t*)p;
      out.insert(out.end(), b, b + n);
    };
    put32(kMagic);
    put32(kVersion);
    put32(gold);
    putRaw(inventory, sizeof(inventory));
    put32((uint32_t)characters.size());
    for (const Character& c : characters) {
      putRaw(&c.d, sizeof(CharacterDetails));
      putRaw(c.scene, sizeof(c.scene));
      put32((uint32_t)c.x);
      put32((uint32_t)c.y);
    }
    return out;
  }

  static bool decode(const std::vector<uint8_t>& in, PlayerSnapshot& out) {
    size_t pos = 0;
    auto get32 = [&](uint32_t& v) {
      if (pos + 4 > in.size()) {
        return false;
      }
      v = (uint32_t)in[pos] | ((uint32_t)in[pos + 1] << 8) | ((uint32_t)in[pos + 2] << 16) | ((uint32_t)in[pos + 3] << 24);
      pos += 4;
      return true;
    };
    auto getRaw = [&](void* p, size_t n) {
      if (pos + n > in.size()) {
        return false;
      }
      memcpy(p, in.data() + pos, n);
      pos += n;
      return true;
    };
    uint32_t magic, version, count;
    if (!get32(magic) || magic != kMagic || !get32(version) || (version != 1 && version != kVersion)) {
      return false;
    }
    if (!get32(out.gold) || !getRaw(out.inventory, sizeof(out.inventory)) || !get32(count) || count > 10) {
      return false;
    }
    out.characters.assign(count, Character());
    for (uint32_t i = 0; i < count; i++) {
      Character& c = out.characters[i];
      if (!getRaw(&c.d, sizeof(CharacterDetails))) {
        return false;
      }
      if (version >= 2) {
        uint32_t x, y;
        if (!getRaw(c.scene, sizeof(c.scene)) || !get32(x) || !get32(y)) {
          return false;
        }
        c.scene[sizeof(c.scene) - 1] = '\0';
        c.x = (int32_t)x;
        c.y = (int32_t)y;
      }
      int32_t flag = c.d.partyFlag;
      if (!((flag >= 1 && flag <= 10) || (flag >= 11 && flag <= 20))) {
        return false;
      }
    }
    return pos == in.size();
  }
};

} // namespace mp
