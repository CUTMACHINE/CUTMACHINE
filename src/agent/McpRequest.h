#pragma once

// #423 -- what a client says about a request while it runs, and what the
// server says back: notifications/cancelled (the client gave up on it) and
// notifications/progress (how far it is, when the client asked with a
// progressToken).
//
// A transport that reads one line, answers it, then reads the next sees a
// cancellation only once the call it cancels is over: that call runs to
// its end, and every call the client sends after it waits behind it. Seen
// on 7 December 2026: a carton check relayed to the app ran on after the
// client abandoned it at 30 minutes, and the next call never got an answer.
// So each transport of a client (McpServer::ServeStdio, the app's endpoint
// and the relay in front of it, McpEndpoint.h) reads its client on a
// thread of its own (McpLineReader) and applies a cancellation as soon as
// it is read, to the request in flight or to one still queued
// (McpRequestChannel).
//
// What a cancellation stops is up to the tool: the media work it waits on
// stops (an export, a transcription, an analysis, a check: MediaTaskWatch),
// and so does a get_task wait; anything else runs to its end.
// Either way the transport writes no answer to a cancelled request, as the
// protocol asks, but the app's endpoint, whose relay waits for an answer to
// each line it sends.

#include "Json.h"
#include "MediaTaskManager.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// The key a JSON-RPC id is known by: its JSON text, so that 7 and "7" are
// two requests.
std::string McpRequestKey(const mcp_json::Value& id);

// The key of the request `line` holds: one JSON-RPC request, with an id
// and a method. Empty for anything else: a notification, a batch, a
// client's response, what does not parse.
std::string McpRequestLineKey(const std::string& line);

// Whether `line` is a notifications/cancelled; `key` is then the request it
// names (empty when it names none).
bool ReadMcpCancellation(const std::string& line, std::string& key);

// #423 -- how long a request reporting no further progress waits before
// saying it is alive anyway (McpRequest::Progress). Claude Code abandons a
// call that sends neither its answer nor a progress for 30 minutes, without
// a notifications/cancelled: the server goes on with the call, and every
// call behind it waits. Measured with a probe server: a call of 33 minutes
// that sent a progress every 10 s was answered; the same call silent was
// abandoned at 1800 s.
inline constexpr std::chrono::milliseconds kMcpProgressKeepAlive{10000};

// The request a tool is called for, as the tool sees it.
class McpRequest {
public:
    // `notify` writes one line to the client; `progressToken` is the
    // client's `_meta.progressToken`, null when it gave none.
    McpRequest(std::string key, mcp_json::Value progressToken,
               std::function<void(const std::string& line)> notify,
               std::chrono::milliseconds keepAlive = kMcpProgressKeepAlive);

    const std::string& Key() const { return key_; }

    // Set when the client cancelled it; a long tool's work reads it.
    bool Cancelled() const { return cancelled_.load(); }
    const std::atomic_bool* CancelFlag() const { return &cancelled_; }
    void Cancel() { cancelled_.store(true); }

    // notifications/progress for this request: `fraction` of the work done
    // (as `progress` out of a `total` of 1) and what runs. Sent only with a
    // token and somewhere to write, and never once cancelled. The protocol
    // requires progress to increase with each notification: a report whose
    // fraction is not above the last one sent -- the same frame count
    // again, or the next piece of a call that runs several, starting over
    // at 0 -- is sent only once `keepAlive` has passed since the last
    // notification, a hair above it, so that a call that works keeps
    // telling the client it is alive. A fraction is held below 1, which
    // leaves room above for the pieces that may follow. A call that reports
    // nothing sends nothing: one that hangs is still abandoned.
    void Progress(double fraction, const std::string& message);

private:
    std::string key_;
    mcp_json::Value token_;
    std::function<void(const std::string& line)> notify_;
    std::chrono::milliseconds keep_alive_;
    std::mutex progress_mutex_;
    // The last progress sent, in millionths; -1 before the first.
    int64_t sent_ = -1;
    std::chrono::steady_clock::time_point sent_at_;
    std::atomic_bool cancelled_{false};
};

// The request the calling thread serves: the tools/call McpServer is
// dispatching through a channel. nullptr otherwise (over HTTP, in a
// background task's worker, in a test calling the server without a
// channel).
McpRequest* CurrentMcpRequest();

// Sets CurrentMcpRequest for its own lifetime, and, for a request, the
// thread's MediaTaskWatch (MediaTaskManager.h): the media work the tool
// waits on -- an export, a transcription, an analysis, a check -- is then
// cancelled with the request and reports its progress to it.
class ScopedMcpRequest {
public:
    explicit ScopedMcpRequest(McpRequest* request);
    ~ScopedMcpRequest();
    ScopedMcpRequest(const ScopedMcpRequest&) = delete;
    ScopedMcpRequest& operator=(const ScopedMcpRequest&) = delete;

private:
    McpRequest* previous_;
    std::optional<ScopedMediaTaskWatch> watch_;
};

// One client connection's requests: those being served, and those the
// client cancelled. Thread-safe: the reading thread cancels while the
// serving thread serves.
class McpRequestChannel {
public:
    using Notify = std::function<void(const std::string& line)>;

    // `notify` writes one line to the client, from whichever thread serves;
    // empty, progress goes nowhere.
    explicit McpRequestChannel(Notify notify = {});

    // The app's endpoint writes notifications only to a relay that forwards
    // them (McpEndpoint.cc): set once the relay said it does.
    void SetNotify(Notify notify);

    // The reading thread's side: remember requests before queuing them, or
    // apply a cancellation to one already received. Returns true for a
    // cancellation, which a relay also forwards to the app.
    bool Receive(const std::string& line);
    void Cancel(const std::string& key);

    enum class SendResult : uint8_t { Cancelled, Sent, Failed };
    // A relay's write and its cancellation must stay in that order. Hold
    // cancellation until `send` wrote the request, or skip that write if
    // it was already cancelled. `send` must not call this channel again.
    SendResult Send(const std::string& key, const std::function<bool()>& send);

    // Once a message has been served or discarded, after its answer was
    // written or suppressed. Its cancellations can then be forgotten.
    void Finish(const std::string& line);

    // Whether the client cancelled the request known by `key`.
    bool WasCancelled(const std::string& key) const;

    // The serving side: a tools/call begins, and ends. A request cancelled
    // before it began begins cancelled.
    std::shared_ptr<McpRequest> Begin(const mcp_json::Value& id,
                                      const mcp_json::Value* progressToken);
    void End(const std::shared_ptr<McpRequest>& request);

private:
    friend class ScopedMcpMessage;
    void Finish(const std::vector<std::string>& keys);

    mutable std::mutex mutex_;
    Notify notify_;
    std::vector<std::shared_ptr<McpRequest>> serving_;
    // #423 -- cancellation lives as long as its queued message, not as one
    // of the latest 64 keys: a burst must not revive an earlier request.
    // Each occurrence has its own flag: a reused ID can arrive as the old
    // answer is written, before the serving thread releases that message.
    std::map<std::string, std::deque<bool>> pending_;
};

// Every exit from serving a received message (including a cancelled one)
// releases its channel state, after the transport dealt with its answer.
class ScopedMcpMessage {
public:
    ScopedMcpMessage(McpRequestChannel& channel, const std::string& line);
    ~ScopedMcpMessage();
    ScopedMcpMessage(const ScopedMcpMessage&) = delete;
    ScopedMcpMessage& operator=(const ScopedMcpMessage&) = delete;

private:
    McpRequestChannel& channel_;
    // Parse before serving, not while releasing state during unwinding.
    std::vector<std::string> keys_;
};

// Reads one message per line from `fd` (a pipe or a socket) on a thread of
// its own, so that a transport hears its client while a request runs. Each
// line is handed to `onLine` on that thread as it is read -- a cancellation
// is applied there -- then queued for Pop.
class McpLineReader {
public:
    using OnLine = std::function<void(const std::string& line)>;

    McpLineReader(int fd, OnLine onLine);
    // A stdio transport's input: its descriptor when it has one; a stream
    // without (fmemopen, as tests feed a server) is read with getline,
    // which reaches its end without waiting, and Stop does not interrupt.
    McpLineReader(std::FILE* stream, OnLine onLine);
    ~McpLineReader();
    McpLineReader(const McpLineReader&) = delete;
    McpLineReader& operator=(const McpLineReader&) = delete;

    // The next line, waiting for it; false once the input ended (or Stop
    // was called) and every line read was taken.
    bool Pop(std::string& line);
    // Whether the input ended on a read error rather than its end.
    bool Failed() const;
    // Stops reading and waits for the thread. The lines read stay queued.
    void Stop();

private:
    void Run();
    void RunStream();
    void Push(std::string line);
    void Start();

    int fd_;
    std::FILE* stream_ = nullptr;
    int wake_[2] = {-1, -1};
    OnLine on_line_;
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::string> lines_;
    bool ended_ = false;
    bool failed_ = false;
    std::thread thread_;
};
