// #423 -- cancellation must survive a burst of queued requests, and end
// with its message rather than poisoning a later use of the same ID.

#include "McpRequest.h"

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include "TestSupport.h"

namespace {

std::string Call(int id) {
    return "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
           ",\"method\":\"tools/"
           "call\",\"params\":{\"name\":\"list_timelines\"}}";
}

void CheckQueuedBurst() {
    McpRequestChannel channel;
    std::vector<std::string> queued;
    for (int id = 1; id <= 256; ++id) {
        queued.push_back(Call(id));
        channel.Receive(queued.back());
    }
    for (int id = 1; id <= 256; ++id) {
        channel.Cancel(std::to_string(id));
    }
    for (int id = 1; id <= 256; ++id) {
        const std::string& line = queued[id - 1];
        {
            ScopedMcpMessage served(channel, line);
            Check(channel.WasCancelled(std::to_string(id)),
                  "queued cancellation survives the burst: " +
                      std::to_string(id));
            const auto request =
                channel.Begin(mcp_json::Value::MakeInt(id), nullptr);
            Check(request->Cancelled(), "a cancelled request starts cancelled");
            channel.End(request);
            Check(channel.WasCancelled(request->Key()),
                  "ending the tool keeps cancellation until its answer is "
                  "suppressed");
        }
        Check(!channel.WasCancelled(std::to_string(id)),
              "discarding the message releases its cancellation");
        channel.Receive(line);
        const auto reused =
            channel.Begin(mcp_json::Value::MakeInt(id), nullptr);
        Check(!reused->Cancelled(), "a completed ID can be reused");
        channel.End(reused);
        channel.Finish(line);
    }
}

void CheckRunningAndUnknown() {
    McpRequestChannel channel;
    const std::string running = Call(1);
    channel.Receive(running);
    const auto request = channel.Begin(mcp_json::Value::MakeInt(1), nullptr);
    channel.Cancel("1");
    for (int id = 2; id <= 257; ++id) {
        channel.Cancel(std::to_string(id));
    }
    Check(request->Cancelled() && channel.WasCancelled("1"),
          "unknown cancellations do not revive the running request");
    channel.End(request);
    channel.Finish(running);
    for (int id = 1; id <= 257; ++id) {
        const std::string line = Call(id);
        channel.Receive(line);
        Check(!channel.WasCancelled(std::to_string(id)),
              "cancelling an unknown or completed ID leaves no future state");
        channel.Finish(line);
    }
}

void CheckMessageLifetime() {
    McpRequestChannel channel;
    const std::string line = Call(7);
    channel.Receive(line);
    channel.Cancel("7");
    // The reading thread can receive a new message as the serving thread
    // writes an answer, before that message's scope releases the old one.
    channel.Receive(line);
    channel.Finish(line);
    Check(!channel.WasCancelled("7"),
          "a reused ID does not inherit the previous message's cancellation");
    channel.Finish(line);
    Check(!channel.WasCancelled("7"), "the last message releases its state");

    channel.Receive(line);
    channel.Receive(line);
    channel.Cancel("7");
    Check(!channel.WasCancelled("7"),
          "cancelling the reused ID does not change the previous reply");
    channel.Finish(line);
    Check(channel.WasCancelled("7"),
          "the reused ID keeps its own cancellation after the old reply");
    channel.Finish(line);

    const std::string batch =
        R"([{"id":7,"method":"ping"},{"id":"7","method":"ping"}])";
    channel.Receive(batch);
    channel.Cancel("7");
    Check(channel.WasCancelled("7") && !channel.WasCancelled("\"7\""),
          "numeric and string IDs are distinct in a batch too");
    channel.Finish(batch);
    Check(!channel.WasCancelled("7"), "finishing a batch releases its IDs");
}

void CheckForwardingOrder() {
    using SendResult = McpRequestChannel::SendResult;
    McpRequestChannel channel;
    const std::string line = Call(1);
    channel.Receive(line);
    channel.Cancel("1");
    bool written = false;
    Check(channel.Send("1",
                       [&] {
                           written = true;
                           return true;
                       }) == SendResult::Cancelled &&
              !written,
          "a cancellation before forwarding skips the request write");
    channel.Finish(line);
    channel.Receive(line);
    Check(channel.Send("1", [] { return false; }) == SendResult::Failed,
          "a write failure is distinct from a skipped cancelled request");

    std::promise<void> entered;
    auto writing = entered.get_future();
    std::promise<void> release;
    auto mayWrite = release.get_future();
    std::atomic_bool requestWritten{false};
    SendResult sent = SendResult::Failed;
    std::thread sender([&] {
        sent = channel.Send("1", [&] {
            entered.set_value();
            mayWrite.wait();
            requestWritten.store(true);
            return true;
        });
    });
    const bool started =
        writing.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    Check(started, "the relay starts writing the request");
    if (!started) {
        release.set_value();
        sender.join();
        return;
    }
    auto cancelled = std::async(std::launch::async, [&] {
        channel.Cancel("1");
        return requestWritten.load();
    });
    Check(cancelled.wait_for(std::chrono::milliseconds(50)) ==
              std::future_status::timeout,
          "a cancellation cannot overtake the request write");
    release.set_value();
    sender.join();
    Check(cancelled.get() && sent == SendResult::Sent &&
              channel.WasCancelled("1"),
          "the request is written before cancellation can be forwarded");
    channel.Finish(line);
}

}  // namespace

int main() {
    Test("queued cancellation burst and ID reuse", CheckQueuedBurst);
    Test("running, unknown and completed cancellations",
         CheckRunningAndUnknown);
    Test("message lifetime and batch IDs", CheckMessageLifetime);
    Test("forwarding and cancellation order", CheckForwardingOrder);
    return failures == 0 ? 0 : 1;
}
