// Little-endian binary codec and TCP stream framing shared by the server and the client.
//
// Every message on the wire is one frame:
//
//   u32 length   number of bytes that follow (type + payload), at most kMaxFrameBytes
//   u16 type     a MsgType value (Messages.hpp)
//   ...          the payload, encoded by the message's write()
//
// Primitives are little-endian. Strings are u16 length + bytes (no terminator), blobs are u32 length + bytes.
// A reader that runs past the end sets its error flag instead of throwing; decoders return reader.ok().
#ifndef HZNET_CODEC_HPP
#define HZNET_CODEC_HPP

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace hznet {

constexpr uint32_t kMaxFrameBytes = 16u * 1024u * 1024u;
constexpr uint16_t kMaxStringBytes = 0xffff;

class Writer {
public:
  std::vector<uint8_t> bytes;

  void u8(uint8_t v) { bytes.push_back(v); }
  void u16(uint16_t v) {
    u8((uint8_t)v);
    u8((uint8_t)(v >> 8));
  }
  void u32(uint32_t v) {
    u16((uint16_t)v);
    u16((uint16_t)(v >> 16));
  }
  void u64(uint64_t v) {
    u32((uint32_t)v);
    u32((uint32_t)(v >> 32));
  }
  void i16(int16_t v) { u16((uint16_t)v); }
  void i32(int32_t v) { u32((uint32_t)v); }
  void raw(const void* data, size_t size) {
    const uint8_t* p = (const uint8_t*)data;
    bytes.insert(bytes.end(), p, p + size);
  }
  void str(const std::string& s) {
    size_t n = s.size() > kMaxStringBytes ? kMaxStringBytes : s.size();
    u16((uint16_t)n);
    raw(s.data(), n);
  }
  void blob(const std::vector<uint8_t>& b) {
    u32((uint32_t)b.size());
    raw(b.data(), b.size());
  }
};

class Reader {
public:
  Reader(const uint8_t* data, size_t size) : p_(data), end_(data + size) {}
  explicit Reader(const std::vector<uint8_t>& v) : Reader(v.data(), v.size()) {}

  bool ok() const { return ok_; }
  bool atEnd() const { return p_ == end_; }
  size_t remaining() const { return (size_t)(end_ - p_); }

  uint8_t u8() {
    if (!need(1)) {
      return 0;
    }
    return *p_++;
  }
  uint16_t u16() {
    uint16_t lo = u8();
    return (uint16_t)(lo | ((uint16_t)u8() << 8));
  }
  uint32_t u32() {
    uint32_t lo = u16();
    return lo | ((uint32_t)u16() << 16);
  }
  uint64_t u64() {
    uint64_t lo = u32();
    return lo | ((uint64_t)u32() << 32);
  }
  int16_t i16() { return (int16_t)u16(); }
  int32_t i32() { return (int32_t)u32(); }
  bool raw(void* out, size_t size) {
    if (!need(size)) {
      return false;
    }
    memcpy(out, p_, size);
    p_ += size;
    return true;
  }
  std::string str() {
    uint16_t n = u16();
    if (!need(n)) {
      return std::string();
    }
    std::string s((const char*)p_, n);
    p_ += n;
    return s;
  }
  std::vector<uint8_t> blob(uint32_t maxBytes = kMaxFrameBytes) {
    uint32_t n = u32();
    if (n > maxBytes || !need(n)) {
      ok_ = false;
      return {};
    }
    std::vector<uint8_t> b(p_, p_ + n);
    p_ += n;
    return b;
  }
  // Marks the reader as failed (used by decoders for semantic checks, e.g. a count that is too large).
  void fail() { ok_ = false; }

private:
  bool need(size_t n) {
    if (!ok_ || (size_t)(end_ - p_) < n) {
      ok_ = false;
      return false;
    }
    return true;
  }
  const uint8_t* p_;
  const uint8_t* end_;
  bool ok_ = true;
};

// Encodes a message as one complete frame (length + type + payload).
template <typename Msg>
std::vector<uint8_t> encodeFrame(const Msg& msg) {
  Writer w;
  w.u32(0);
  w.u16((uint16_t)Msg::kType);
  msg.write(w);
  uint32_t len = (uint32_t)(w.bytes.size() - 4);
  w.bytes[0] = (uint8_t)len;
  w.bytes[1] = (uint8_t)(len >> 8);
  w.bytes[2] = (uint8_t)(len >> 16);
  w.bytes[3] = (uint8_t)(len >> 24);
  return std::move(w.bytes);
}

// Decodes a payload into a message. Fails on truncated or trailing bytes.
template <typename Msg>
bool decodePayload(const std::vector<uint8_t>& payload, Msg& out) {
  Reader r(payload);
  out.read(r);
  return r.ok() && r.atEnd();
}

// Reassembles frames from a TCP byte stream.
class FrameDecoder {
public:
  struct Frame {
    uint16_t type;
    std::vector<uint8_t> payload;
  };

  void feed(const uint8_t* data, size_t size) { buffer_.insert(buffer_.end(), data, data + size); }

  // Returns false when no complete frame is buffered. Sets broken() on a frame that is too large or empty.
  bool next(Frame& out) {
    if (broken_ || buffer_.size() - offset_ < 4) {
      compact();
      return false;
    }
    const uint8_t* p = buffer_.data() + offset_;
    uint32_t len = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    if (len < 2 || len > kMaxFrameBytes) {
      broken_ = true;
      return false;
    }
    if (buffer_.size() - offset_ < 4 + (size_t)len) {
      compact();
      return false;
    }
    out.type = (uint16_t)(p[4] | (p[5] << 8));
    out.payload.assign(p + 6, p + 4 + len);
    offset_ += 4 + len;
    return true;
  }

  bool broken() const { return broken_; }

private:
  void compact() {
    if (offset_ > 0 && offset_ * 2 >= buffer_.size()) {
      buffer_.erase(buffer_.begin(), buffer_.begin() + (std::ptrdiff_t)offset_);
      offset_ = 0;
    }
  }
  std::vector<uint8_t> buffer_;
  size_t offset_ = 0;
  bool broken_ = false;
};

} // namespace hznet

#endif
