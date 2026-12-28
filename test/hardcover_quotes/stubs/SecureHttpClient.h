#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

// What Hardcover does with one request that reaches it (or fails to).
struct FakeReply {
  int status = 200;  // < 0: no answer; `stage` is then where the client gave up
  std::string body;
  const char* stage = "";
};

struct FakeServer {
  std::deque<FakeReply> script;       // one per request; an empty script answers {"data":{}}
  std::vector<std::string> received;  // bodies that arrived, whether or not they were answered
};
inline FakeServer fakeServer;

namespace freeink {

// As the real client where it matters here: a request that gets no answer on a
// kept-alive connection is sent a second time by itself, on a new one.
class SecureHttpClient {
 public:
  using DataCallback = std::function<bool(const uint8_t*, size_t)>;
  struct Diagnostics {
    const char* stage = "";
    unsigned long elapsedMs = 0;
    size_t partialBytes = 0;
    int available = 0;
    bool connected = false;
    bool reusedConnection = false;
    char partial[40] = {};
  };

  void setInsecure() {}
  void setReuse(bool) {}
  void setTimeout(uint32_t) {}
  bool begin(const char*) { return true; }
  void addHeader(const std::string&, const std::string&) {}
  const Diagnostics& lastFailure() const { return failure; }

  int sendRequest(const char*, const uint8_t* payload, const size_t length, const DataCallback& onData) {
    const std::string body(reinterpret_cast<const char*>(payload), length);
    for (int attempt = 0;; attempt++) {
      FakeReply reply{200, "{\"data\":{}}", ""};
      if (!fakeServer.script.empty()) {
        reply = fakeServer.script.front();
        fakeServer.script.pop_front();
      }
      const std::string stage = reply.stage;
      if (stage != "connect" && stage != "write") fakeServer.received.push_back(body);
      if (reply.status < 0) {
        failure.stage = reply.stage;
        const bool resend = keptAlive && attempt == 0 && stage != "connect";
        keptAlive = false;
        if (resend) continue;
        return -1;
      }
      keptAlive = true;
      if (!reply.body.empty()) onData(reinterpret_cast<const uint8_t*>(reply.body.data()), reply.body.size());
      return reply.status;
    }
  }

 private:
  bool keptAlive = false;
  Diagnostics failure;
};

}  // namespace freeink
