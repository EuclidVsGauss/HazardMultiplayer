#include "NetClient.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hzclient {

NetClient::~NetClient() { close(); }

bool NetClient::connect(const std::string& host, uint16_t port, std::string& error) {
  addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  int rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
  if (rc != 0) {
    error = gai_strerror(rc);
    return false;
  }
  for (addrinfo* a = res; a != nullptr; a = a->ai_next) {
    int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) {
      continue;
    }
    if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
      fd_ = fd;
      break;
    }
    error = strerror(errno);
    ::close(fd);
  }
  freeaddrinfo(res);
  if (fd_ < 0) {
    return false;
  }
  int one = 1;
  setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
  setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
  fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL, 0) | O_NONBLOCK);
  return true;
}

bool NetClient::poll(std::vector<hznet::FrameDecoder::Frame>& frames) {
  if (fd_ < 0) {
    return false;
  }
  flush();
  uint8_t buf[65536];
  while (true) {
    ssize_t r = recv(fd_, buf, sizeof(buf), 0);
    if (r > 0) {
      decoder_.feed(buf, (size_t)r);
      continue;
    }
    if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
      hznet::FrameDecoder::Frame f;
      while (decoder_.next(f)) {
        frames.push_back(std::move(f));
      }
      close();
      return false;
    }
    break;
  }
  hznet::FrameDecoder::Frame f;
  while (decoder_.next(f)) {
    frames.push_back(std::move(f));
  }
  if (decoder_.broken()) {
    close();
    return false;
  }
  return true;
}

void NetClient::flush() {
  size_t pos = 0;
  while (fd_ >= 0 && pos < out_.size()) {
#ifdef MSG_NOSIGNAL
    ssize_t w = ::send(fd_, out_.data() + pos, out_.size() - pos, MSG_NOSIGNAL);
#else
    ssize_t w = ::send(fd_, out_.data() + pos, out_.size() - pos, 0);
#endif
    if (w > 0) {
      pos += (size_t)w;
      continue;
    }
    if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      break;
    }
    close();
    return;
  }
  out_.erase(out_.begin(), out_.begin() + (std::ptrdiff_t)pos);
}

void NetClient::close() {
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
}

} // namespace hzclient
