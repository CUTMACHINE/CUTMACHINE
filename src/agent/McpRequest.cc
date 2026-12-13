#include "McpRequest.h"

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <utility>

using mcp_json::Value;

namespace {

thread_local McpRequest* current_request = nullptr;

// #423 -- progress is counted in millionths: a number is written with six
// decimals (Value::MakeDouble), so two values closer than that would be
// written alike, and progress must increase as the client reads it.
constexpr int64_t kProgressUnits = 1000000;
// The most a reported fraction is sent as: 1 is the answer's, and what is
// left above gives the keep-alives of the pieces that follow room to
// increase, one millionth each: ten thousand of them, more than a day
// (McpRequest::Progress).
constexpr int64_t kHighestProgress = 990000;

std::string RequestKey(const Value& message) {
    if (!message.IsObject()) {
        return {};
    }
    const Value* id = message.Find("id");
    const Value* method = message.Find("method");
    if (id == nullptr || method == nullptr || !method->IsString() ||
        !(id->IsString() || id->IsNumber())) {
        return {};
    }
    return McpRequestKey(*id);
}

std::vector<std::string> RequestKeys(const std::string& line) {
    Value message;
    std::string error;
    if (!Value::Parse(line, message, error)) {
        return {};
    }
    std::vector<std::string> keys;
    const auto add = [&](const Value& request) {
        std::string key = RequestKey(request);
        if (!key.empty()) {
            keys.push_back(std::move(key));
        }
    };
    if (message.IsArray()) {
        for (const Value& request : message.AsArray()) {
            add(request);
        }
    } else {
        add(message);
    }
    return keys;
}

}  // namespace

std::string McpRequestKey(const Value& id) { return id.Dump(); }

std::string McpRequestLineKey(const std::string& line) {
    Value message;
    std::string error;
    return Value::Parse(line, message, error) ? RequestKey(message)
                                              : std::string();
}

bool ReadMcpCancellation(const std::string& line, std::string& key) {
    key.clear();
    // A tools/call can be a whole subtitle file on one line: parsed only
    // when it may be a cancellation.
    if (line.find("notifications/cancelled") == std::string::npos) {
        return false;
    }
    Value message;
    std::string error;
    if (!Value::Parse(line, message, error) || !message.IsObject()) {
        return false;
    }
    const Value* method = message.Find("method");
    if (method == nullptr || !method->IsString() ||
        method->AsString() != "notifications/cancelled" ||
        message.Find("id") != nullptr) {
        return false;
    }
    const Value* params = message.Find("params");
    const Value* requestId = params != nullptr && params->IsObject()
                                 ? params->Find("requestId")
                                 : nullptr;
    if (requestId != nullptr &&
        (requestId->IsString() || requestId->IsNumber()))
        key = McpRequestKey(*requestId);
    return true;
}

McpRequest::McpRequest(std::string key, Value progressToken,
                       std::function<void(const std::string& line)> notify,
                       std::chrono::milliseconds keepAlive)
    : key_(std::move(key)),
      token_(std::move(progressToken)),
      notify_(std::move(notify)),
      keep_alive_(keepAlive) {}

void McpRequest::Progress(double fraction, const std::string& message) {
    if (!notify_ || !(token_.IsString() || token_.IsNumber()) || Cancelled()) {
        return;
    }
    int64_t value = std::min(
        kHighestProgress,
        static_cast<int64_t>(
            std::llround(std::clamp(fraction, 0.0, 1.0) * kProgressUnits)));
    std::string line;
    {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (value <= sent_) {
            if (now - sent_at_ < keep_alive_ || sent_ + 1 >= kProgressUnits) {
                return;
            }
            value = sent_ + 1;
        }
        sent_ = value;
        sent_at_ = now;
        Value params = Value::MakeObject();
        params.Set("progressToken", token_);
        params.Set("progress",
                   Value::MakeDouble(static_cast<double>(value) /
                                     static_cast<double>(kProgressUnits)));
        params.Set("total", Value::MakeInt(1));
        if (!message.empty()) {
            params.Set("message", Value::MakeString(message));
        }
        Value notification = Value::MakeObject();
        notification.Set("jsonrpc", Value::MakeString("2.0"));
        notification.Set("method", Value::MakeString("notifications/progress"));
        notification.Set("params", std::move(params));
        line = notification.Dump();
    }
    notify_(line);
}

McpRequest* CurrentMcpRequest() { return current_request; }

ScopedMcpRequest::ScopedMcpRequest(McpRequest* request)
    : previous_(current_request) {
    current_request = request;
    if (request != nullptr) {
        MediaTaskWatch watch;
        watch.cancel = request->CancelFlag();
        watch.progress = [request](double fraction, const std::string& detail) {
            request->Progress(fraction, detail);
        };
        watch_.emplace(std::move(watch));
    }
}

ScopedMcpRequest::~ScopedMcpRequest() { current_request = previous_; }

McpRequestChannel::McpRequestChannel(Notify notify)
    : notify_(std::move(notify)) {}

void McpRequestChannel::SetNotify(Notify notify) {
    std::lock_guard<std::mutex> lock(mutex_);
    notify_ = std::move(notify);
}

bool McpRequestChannel::Receive(const std::string& line) {
    std::string key;
    if (!ReadMcpCancellation(line, key)) {
        const std::vector<std::string> keys = RequestKeys(line);
        std::lock_guard<std::mutex> lock(mutex_);
        for (const std::string& received : keys) {
            pending_[received].push_back(false);
        }
        return false;
    }
    if (!key.empty()) {
        Cancel(key);
    }
    return true;
}

void McpRequestChannel::Cancel(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = pending_.find(key);
    if (found != pending_.end()) {
        found->second.back() = true;
    }
    // If the ID was reused while its old reply was being written, the
    // cancellation names the new message, not that completed invocation.
    if (found == pending_.end() || found->second.size() == 1) {
        for (const std::shared_ptr<McpRequest>& request : serving_) {
            if (request->Key() == key) {
                request->Cancel();
            }
        }
    }
}

McpRequestChannel::SendResult McpRequestChannel::Send(
    const std::string& key, const std::function<bool()>& send) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = pending_.find(key);
    if (found != pending_.end() && found->second.front()) {
        return SendResult::Cancelled;
    }
    return send() ? SendResult::Sent : SendResult::Failed;
}

void McpRequestChannel::Finish(const std::string& line) {
    Finish(RequestKeys(line));
}

void McpRequestChannel::Finish(const std::vector<std::string>& keys) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const std::string& key : keys) {
        const auto found = pending_.find(key);
        if (found != pending_.end()) {
            found->second.pop_front();
            if (found->second.empty()) {
                pending_.erase(found);
            }
        }
    }
}

bool McpRequestChannel::WasCancelled(const std::string& key) const {
    if (key.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = pending_.find(key);
    return found != pending_.end() && found->second.front();
}

std::shared_ptr<McpRequest> McpRequestChannel::Begin(
    const Value& id, const Value* progressToken) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string key = McpRequestKey(id);
    // The notify of the moment, copied: the endpoint sets it once, from the
    // reading side of the same connection, before any request needs it.
    auto request = std::make_shared<McpRequest>(
        key, progressToken != nullptr ? *progressToken : Value::MakeNull(),
        notify_);
    const auto found = pending_.find(key);
    if (found != pending_.end() && found->second.front()) {
        request->Cancel();
    }
    serving_.push_back(request);
    return request;
}

void McpRequestChannel::End(const std::shared_ptr<McpRequest>& request) {
    std::lock_guard<std::mutex> lock(mutex_);
    serving_.erase(std::remove(serving_.begin(), serving_.end(), request),
                   serving_.end());
}

ScopedMcpMessage::ScopedMcpMessage(McpRequestChannel& channel,
                                   const std::string& line)
    : channel_(channel), keys_(RequestKeys(line)) {}

ScopedMcpMessage::~ScopedMcpMessage() { channel_.Finish(keys_); }

McpLineReader::McpLineReader(int fd, OnLine onLine)
    : fd_(fd), on_line_(std::move(onLine)) {
    Start();
}

McpLineReader::McpLineReader(std::FILE* stream, OnLine onLine)
    : fd_(::fileno(stream)), on_line_(std::move(onLine)) {
    if (fd_ < 0) stream_ = stream;
    Start();
}

void McpLineReader::Start() {
    if (stream_ == nullptr && ::pipe(wake_) != 0) {
        wake_[0] = wake_[1] = -1;
    }
    thread_ = std::thread([this] {
        if (stream_ != nullptr) {
            RunStream();
        } else {
            Run();
        }
    });
}

void McpLineReader::Push(std::string line) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (on_line_) on_line_(line);
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.push_back(std::move(line));
    ready_.notify_one();
}

void McpLineReader::RunStream() {
    char* buffer = nullptr;
    size_t capacity = 0;
    ssize_t length = 0;
    while ((length = getline(&buffer, &capacity, stream_)) != -1) {
        std::string line(buffer, static_cast<size_t>(length));
        if (!line.empty() && line.back() == '\n') line.pop_back();
        Push(std::move(line));
    }
    std::free(buffer);
    std::lock_guard<std::mutex> lock(mutex_);
    ended_ = true;
    failed_ = std::ferror(stream_) != 0;
    ready_.notify_all();
}

McpLineReader::~McpLineReader() {
    Stop();
    for (int& end : wake_) {
        if (end >= 0) ::close(end);
        end = -1;
    }
}

void McpLineReader::Run() {
    std::string buffer;
    bool failed = false;
    bool atEnd = false;
    for (;;) {
        pollfd watched[2] = {{fd_, POLLIN, 0}, {wake_[0], POLLIN, 0}};
        const nfds_t count = wake_[0] >= 0 ? 2 : 1;
        if (::poll(watched, count, -1) < 0) {
            if (errno == EINTR) continue;
            failed = true;
            break;
        }
        if (count == 2 && (watched[1].revents & POLLIN) != 0) {
            break;
        }
        if (watched[0].revents == 0) continue;
        char chunk[65536];
        const ssize_t received = ::read(fd_, chunk, sizeof(chunk));
        if (received < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            failed = true;
            break;
        }
        if (received == 0) {
            atEnd = true;
            break;
        }
        buffer.append(chunk, static_cast<size_t>(received));
        size_t end = 0;
        while ((end = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, end);
            buffer.erase(0, end + 1);
            Push(std::move(line));
        }
    }
    // A last line without its newline is still a message, as getline gave
    // it before; not the half a line Stop interrupts.
    if (atEnd && !buffer.empty()) {
        Push(std::move(buffer));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    ended_ = true;
    failed_ = failed;
    ready_.notify_all();
}

bool McpLineReader::Pop(std::string& line) {
    std::unique_lock<std::mutex> lock(mutex_);
    ready_.wait(lock, [this] { return !lines_.empty() || ended_; });
    if (lines_.empty()) {
        return false;
    }
    line = std::move(lines_.front());
    lines_.pop_front();
    return true;
}

bool McpLineReader::Failed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return failed_;
}

void McpLineReader::Stop() {
    if (wake_[1] >= 0) {
        const char byte = 0;
        while (::write(wake_[1], &byte, 1) < 0 && errno == EINTR) {
        }
    }
    if (thread_.joinable()) thread_.join();
}
