#include "Net.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hzserver {

static void setNonBlocking(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

NetServer::~NetServer() {
  for (auto& kv : conns_) {
    ::close(kv.second.fd);
  }
  if (listenFd_ >= 0) {
    ::close(listenFd_);
  }
}

bool NetServer::listen(uint16_t port, std::string& error) {
  listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
  if (listenFd_ < 0) {
    error = strerror(errno);
    return false;
  }
  int one = 1;
  setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);
  if (bind(listenFd_, (sockaddr*)&addr, sizeof(addr)) != 0 || ::listen(listenFd_, 16) != 0) {
    error = strerror(errno);
    return false;
  }
  setNonBlocking(listenFd_);
  return true;
}

void NetServer::poll(int timeoutMs) {
  std::vector<pollfd> fds;
  std::vector<int> ids;
  fds.push_back({listenFd_, POLLIN, 0});
  ids.push_back(0);
  for (auto& kv : conns_) {
    short ev = POLLIN;
    if (kv.second.outPos < kv.second.out.size()) {
      ev |= POLLOUT;
    }
    fds.push_back({kv.second.fd, ev, 0});
    ids.push_back(kv.first);
  }
  int n = ::poll(fds.data(), (nfds_t)fds.size(), timeoutMs < 0 ? 0 : timeoutMs);
  if (n <= 0) {
    return;
  }
  if (fds[0].revents & POLLIN) {
    while (true) {
      sockaddr_in peer;
      socklen_t len = sizeof(peer);
      int fd = accept(listenFd_, (sockaddr*)&peer, &len);
      if (fd < 0) {
        break;
      }
      setNonBlocking(fd);
      int one = 1;
      setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
      setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
      int id = nextId_++;
      conns_[id].fd = fd;
      char buf[64];
      inet_ntop(AF_INET, &peer.sin_addr, buf, sizeof(buf));
      if (cb_.onConnect) {
        cb_.onConnect(id, std::string(buf) + ":" + std::to_string(ntohs(peer.sin_port)));
      }
    }
  }
  for (size_t i = 1; i < fds.size(); i++) {
    int id = ids[i];
    auto it = conns_.find(id);
    if (it == conns_.end()) {
      continue;
    }
    Conn& c = it->second;
    if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
      if (!(fds[i].revents & POLLIN)) {
        drop(id);
        continue;
      }
    }
    if (fds[i].revents & POLLIN) {
      uint8_t buf[65536];
      bool dead = false;
      while (true) {
        ssize_t r = recv(c.fd, buf, sizeof(buf), 0);
        if (r > 0) {
          c.decoder.feed(buf, (size_t)r);
          continue;
        }
        if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
          dead = true;
        }
        break;
      }
      hznet::FrameDecoder::Frame f;
      while (conns_.count(id) && c.decoder.next(f)) {
        if (!c.closing && cb_.onFrame) {
          cb_.onFrame(id, f.type, f.payload);
        }
      }
      if (!conns_.count(id)) {
        continue;
      }
      if (dead || c.decoder.broken()) {
        drop(id);
        continue;
      }
    }
    if (conns_.count(id) && (fds[i].revents & POLLOUT)) {
      flushOut(id, c);
    }
  }
}

void NetServer::flushOut(int connId, Conn& c) {
  while (c.outPos < c.out.size()) {
#ifdef MSG_NOSIGNAL
    ssize_t w = ::send(c.fd, c.out.data() + c.outPos, c.out.size() - c.outPos, MSG_NOSIGNAL);
#else
    ssize_t w = ::send(c.fd, c.out.data() + c.outPos, c.out.size() - c.outPos, 0);
#endif
    if (w > 0) {
      c.outPos += (size_t)w;
      continue;
    }
    if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      break;
    }
    drop(connId);
    return;
  }
  if (c.outPos == c.out.size()) {
    c.out.clear();
    c.outPos = 0;
    if (c.closing) {
      drop(connId);
    }
  }
  else if (c.outPos > (1u << 20)) {
    c.out.erase(c.out.begin(), c.out.begin() + (std::ptrdiff_t)c.outPos);
    c.outPos = 0;
  }
}

void NetServer::send(int connId, std::vector<uint8_t> frame) {
  auto it = conns_.find(connId);
  if (it == conns_.end() || it->second.closing) {
    return;
  }
  Conn& c = it->second;
  c.out.insert(c.out.end(), frame.begin(), frame.end());
  // A client that stops reading must not make the server buffer forever.
  if (c.out.size() - c.outPos > (64u << 20)) {
    drop(connId);
    return;
  }
  flushOut(connId, c);
}

void NetServer::close(int connId, bool flush) {
  auto it = conns_.find(connId);
  if (it == conns_.end()) {
    return;
  }
  if (!flush || it->second.outPos == it->second.out.size()) {
    drop(connId);
    return;
  }
  it->second.closing = true;
}

size_t NetServer::pendingBytes(int connId) const {
  auto it = conns_.find(connId);
  return it == conns_.end() ? 0 : it->second.out.size() - it->second.outPos;
}

void NetServer::drop(int connId) {
  auto it = conns_.find(connId);
  if (it == conns_.end()) {
    return;
  }
  ::close(it->second.fd);
  conns_.erase(it);
  if (cb_.onDisconnect) {
    cb_.onDisconnect(connId);
  }
}

} // namespace hzserver
