// Encodes every message type, decodes it again and compares; also checks framing over a split byte
// stream and that truncated or oversized input is rejected.
#include <cassert>
#include <cstdio>
#include "hznet/Messages.hpp"

using namespace hznet;

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

template <typename Msg>
static Msg roundtrip(const Msg& in) {
  std::vector<uint8_t> frame = encodeFrame(in);
  FrameDecoder dec;
  // Feed byte by byte: framing must survive arbitrary TCP segmentation.
  FrameDecoder::Frame f;
  bool got = false;
  for (uint8_t b : frame) {
    dec.feed(&b, 1);
    if (dec.next(f)) {
      CHECK(!got);
      got = true;
    }
  }
  CHECK(got);
  CHECK(f.type == (uint16_t)Msg::kType);
  Msg out;
  CHECK(decodePayload(f.payload, out));
  // Truncation must fail cleanly.
  if (!f.payload.empty()) {
    std::vector<uint8_t> cut(f.payload.begin(), f.payload.end() - 1);
    Msg tmp;
    CHECK(!decodePayload(cut, tmp));
  }
  return out;
}

static InputState sampleInput() {
  InputState s;
  s.cursorX = 321;
  s.cursorY = 77;
  s.mouse = Mouse_Left;
  s.keys = Key_Space | Key_Control;
  return s;
}

int main() {
  {
    C2S_Hello m;
    m.engineFingerprint = 0x1122334455667788ull;
    m.name = "alice";
    m.password = "secret";
    m.importSave = {1, 2, 3, 4};
    C2S_Hello o = roundtrip(m);
    CHECK(o.protocolVersion == kProtocolVersion && o.engineFingerprint == m.engineFingerprint && o.name == "alice" && o.password == "secret" &&
          o.importSave == m.importSave);
  }
  {
    C2S_Input m;
    m.sceneEpoch = 7;
    m.seq = 99;
    m.input = sampleInput();
    C2S_Input o = roundtrip(m);
    CHECK(o.sceneEpoch == 7 && o.seq == 99 && o.input == m.input);
  }
  {
    C2S_StateHash m;
    m.sceneEpoch = 3;
    m.tick = 450;
    m.hash = 0xdeadbeefcafef00dull;
    C2S_StateHash o = roundtrip(m);
    CHECK(o.sceneEpoch == 3 && o.tick == 450 && o.hash == m.hash);
  }
  {
    C2S_Chat m;
    m.channel = ChatChannel::Private;
    m.target = "bob";
    m.text = "hi";
    C2S_Chat o = roundtrip(m);
    CHECK(o.channel == ChatChannel::Private && o.target == "bob" && o.text == "hi");
  }
  {
    C2S_NewTeam m;
    m.characters = {7, 3};
    C2S_NewTeam o = roundtrip(m);
    CHECK(o.characters == m.characters);
    C2S_LoadTeam l;
    l.slot = 5;
    CHECK(roundtrip(l).slot == 5);
    S2C_TeamList t;
    TeamSummary a;
    a.slot = 0;
    a.sceneName = "k-f01";
    a.characters = {{0, 3}, {1, 2}};
    a.lastPlayedUnix = 1765000000;
    t.teams = {a};
    S2C_TeamList to = roundtrip(t);
    CHECK(to.teams.size() == 1 && to.teams[0].sceneName == "k-f01" && to.teams[0].characters == a.characters && to.teams[0].lastPlayedUnix == a.lastPlayedUnix);
  }
  {
    C2S_Ping m;
    m.nonce = 5;
    m.clientTimeMs = 123456789;
    C2S_Ping o = roundtrip(m);
    CHECK(o.nonce == 5 && o.clientTimeMs == 123456789);
  }
  {
    C2S_SceneReady m;
    m.sceneEpoch = 4;
    CHECK(roundtrip(m).sceneEpoch == 4);
    C2S_RequestResync r;
    r.sceneEpoch = 4;
    r.reason = "gap";
    C2S_RequestResync ro = roundtrip(r);
    CHECK(ro.sceneEpoch == 4 && ro.reason == "gap");
    roundtrip(C2S_Goodbye());
  }
  {
    S2C_Welcome m;
    m.playerId = 12;
    m.motd = "hello";
    S2C_Welcome o = roundtrip(m);
    CHECK(o.playerId == 12 && o.tickRate == kDefaultTickRate && o.motd == "hello");
    S2C_Reject r;
    r.code = RejectCode::BadPassword;
    r.reason = "no";
    S2C_Reject ro = roundtrip(r);
    CHECK(ro.code == RejectCode::BadPassword && ro.reason == "no");
  }
  {
    S2C_SceneEnter m;
    m.sceneEpoch = 9;
    m.sceneName = "k-f01";
    m.rngSeed = 424242;
    m.initialFlags = {{0, 1}, {10, 1}, {11, 1}};
    m.currentTick = 1000;
    Frame f1;
    f1.tick = 1;
    f1.cmds.push_back(Cmd::makeJoin(1, "alice", 13, 20, std::vector<uint8_t>(9344, 0xab)));
    f1.cmds.push_back(Cmd::makeInput(1, sampleInput()));
    Frame f2;
    f2.tick = 500;
    f2.cmds.push_back(Cmd::makeFlag(1000, 1));
    f2.cmds.push_back(Cmd::makeLeave(1, LeaveReason::Transfer));
    f2.cmds.push_back(Cmd::makePresence(2, "bob", {9, 8, 7}));
    f2.cmds.push_back(Cmd::makePartyUpdate(2, {1, 2}));
    m.history = {f1, f2};
    S2C_SceneEnter o = roundtrip(m);
    CHECK(o.sceneEpoch == 9 && o.sceneName == "k-f01" && o.rngSeed == 424242 && o.initialFlags == m.initialFlags && o.currentTick == 1000);
    CHECK(o.history.size() == 2 && o.history[0].tick == 1 && o.history[1].tick == 500);
    CHECK(o.history[0].cmds[0].type == CmdType::PlayerJoin && o.history[0].cmds[0].snapshot.size() == 9344 && o.history[0].cmds[0].x == 13);
    CHECK(o.history[0].cmds[1].input == sampleInput());
    CHECK(o.history[1].cmds[0].flagIndex == 1000 && o.history[1].cmds[0].flagValue == 1);
    CHECK(o.history[1].cmds[1].reason == LeaveReason::Transfer);
    CHECK(o.history[1].cmds[2].type == CmdType::PlayerJoin && o.history[1].cmds[2].presence && o.history[1].cmds[2].snapshot.size() == 3);
    CHECK(!o.history[0].cmds[0].presence);
    CHECK(o.history[1].cmds[3].type == CmdType::PartyUpdate && o.history[1].cmds[3].playerId == 2 && o.history[1].cmds[3].snapshot.size() == 2);
  }
  {
    S2C_SceneFrames m;
    m.sceneEpoch = 2;
    m.firstTick = 77;
    m.ticks = {{}, {Cmd::makeInput(3, sampleInput())}, {}};
    S2C_SceneFrames o = roundtrip(m);
    CHECK(o.sceneEpoch == 2 && o.firstTick == 77 && o.ticks.size() == 3 && o.ticks[1].size() == 1 && o.ticks[1][0].playerId == 3);
  }
  {
    S2C_SceneLeave m;
    m.sceneEpoch = 2;
    m.reason = LeaveReason::Respawn;
    m.nextScene = "rick-h";
    S2C_SceneLeave o = roundtrip(m);
    CHECK(o.reason == LeaveReason::Respawn && o.nextScene == "rick-h");
  }
  {
    S2C_Chat m;
    m.channel = ChatChannel::Private;
    m.fromPlayerId = 4;
    m.fromName = "dee";
    m.toName = "amy";
    m.text = "over here";
    m.serverTimeMs = 5;
    S2C_Chat o = roundtrip(m);
    CHECK(o.channel == ChatChannel::Private && o.fromPlayerId == 4 && o.fromName == "dee" && o.toName == "amy" && o.text == "over here");
  }
  {
    S2C_Presence m;
    m.players.push_back({1, "amy", "k-f01"});
    m.players.push_back({2, "ben", ""});
    S2C_Presence o = roundtrip(m);
    CHECK(o.players.size() == 2 && o.players[0].name == "amy" && o.players[0].sceneName == "k-f01");
  }
  {
    S2C_Notice n;
    n.level = NoticeLevel::Warning;
    n.text = "slow down";
    CHECK(roundtrip(n).text == "slow down");
    S2C_Desync d;
    d.sceneEpoch = 1;
    d.tick = 45;
    CHECK(roundtrip(d).tick == 45);
    S2C_Kick k;
    k.reason = "bye";
    CHECK(roundtrip(k).reason == "bye");
    S2C_Pong p;
    p.nonce = 1;
    p.clientTimeMs = 2;
    p.serverTimeMs = 3;
    S2C_Pong po = roundtrip(p);
    CHECK(po.serverTimeMs == 3);
  }
  {
    // A frame that claims to be larger than the limit breaks the decoder instead of buffering forever.
    FrameDecoder dec;
    uint8_t huge[6] = {0xff, 0xff, 0xff, 0x7f, 0x01, 0x01};
    dec.feed(huge, sizeof(huge));
    FrameDecoder::Frame f;
    CHECK(!dec.next(f));
    CHECK(dec.broken());
    // Unknown command types are rejected.
    Writer w;
    w.u32(1);
    w.u32(1);
    w.u16(1);
    w.u8(99);
    S2C_SceneFrames m;
    CHECK(!decodePayload(w.bytes, m));
  }
  {
    InputState s;
    s.cursorX = -5;
    s.cursorY = 900;
    s.mouse = 0xff;
    s.keys = 0xffffffffu;
    s.sanitize();
    CHECK(s.cursorX == 0 && s.cursorY == 479 && s.mouse == Mouse_AllMask && s.keys == Key_AllMask);
    CHECK(isValidPlayerName("Bob_99") && !isValidPlayerName("") && !isValidPlayerName("bad name") && !isValidPlayerName("waytoolongname1234"));
  }
  printf(failures == 0 ? "all message round trips OK\n" : "%d failures\n", failures);
  return failures == 0 ? 0 : 1;
}
