// Minimal non-blocking TCP server (POSIX sockets + poll). Delivers whole frames (hznet::FrameDecoder).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "hznet/Codec.hpp"

namespace hzserver {

class NetServer {
public:
  struct Callbacks {
    std::function<void(int connId, const std::string& peer)> onConnect;
    std::function<void(int connId, uint16_t type, const std::vector<uint8_t>& payload)> onFrame;
    std::function<void(int connId)> onDisconnect;
  };

  explicit NetServer(Callbacks cb) : cb_(std::move(cb)) {}
  ~NetServer();

  bool listen(uint16_t port, std::string& error);
  // Waits at most timeoutMs for network activity and dispatches it.
  void poll(int timeoutMs);
  void send(int connId, std::vector<uint8_t> frame);
  template <typename Msg>
  void sendMsg(int connId, const Msg& m) {
    send(connId, hznet::encodeFrame(m));
  }
  // Closes after the pending output is written (or at once if `flush` is false).
  void close(int connId, bool flush = true);
  size_t pendingBytes(int connId) const;

private:
  struct Conn {
    int fd = -1;
    hznet::FrameDecoder decoder;
    std::vector<uint8_t> out;
    size_t outPos = 0;
    bool closing = false;
  };
  void drop(int connId);
  void flushOut(int connId, Conn& c);

  Callbacks cb_;
  int listenFd_ = -1;
  int nextId_ = 1;
  std::map<int, Conn> conns_;
};

} // namespace hzserver
