// TCP connection to the server: blocking connect, then non-blocking frame I/O.
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "hznet/Codec.hpp"

namespace hzclient {

class NetClient {
public:
  ~NetClient();
  bool connect(const std::string& host, uint16_t port, std::string& error);
  bool connected() const { return fd_ >= 0; }
  // Reads what arrived; false once the connection is gone.
  bool poll(std::vector<hznet::FrameDecoder::Frame>& frames);
  template <typename Msg>
  void send(const Msg& m) {
    std::vector<uint8_t> f = hznet::encodeFrame(m);
    out_.insert(out_.end(), f.begin(), f.end());
    flush();
  }
  void flush();
  void close();

private:
  int fd_ = -1;
  hznet::FrameDecoder decoder_;
  std::vector<uint8_t> out_;
};

} // namespace hzclient
