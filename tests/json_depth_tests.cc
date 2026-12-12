// Audit of 22 November 2026 (P2). The JSON parser descends once per array
// or object: a JSON-RPC ping of 40 052 bytes, 20 000 arrays deep, made the
// MCP server crash (SIGSEGV) instead of answering. Parse() now refuses a
// document nested more than 512 levels deep (Json.cc). Portable: no AppKit.

#include "Json.h"
#include "McpProjectBackend.h"
#include "McpServer.h"

#include <string>
#include <thread>

#include "TestSupport.h"

namespace {

std::string NestedArrays(size_t levels) {
    return std::string(levels, '[') + std::string(levels, ']');
}

std::string NestedObjects(size_t levels) {
    std::string text;
    for (size_t level = 0; level < levels; ++level) text += "{\"a\":";
    text += "0";
    text += std::string(levels, '}');
    return text;
}

bool Parses(const std::string& text, std::string& error) {
    mcp_json::Value value;
    return mcp_json::Value::Parse(text, value, error);
}

bool RefusedForDepth(const std::string& text) {
    std::string error;
    return !Parses(text, error) &&
           error.find("JSON nests deeper than 512 levels") != std::string::npos;
}

}  // namespace

int main() {
    Test("512 levels parse, 513 are refused", [] {
        std::string error;
        Check(Parses(NestedArrays(512), error), "512 arrays: " + error);
        Check(Parses(NestedObjects(512), error), "512 objects: " + error);
        Check(RefusedForDepth(NestedArrays(513)), "513 arrays");
        Check(RefusedForDepth(NestedObjects(513)), "513 objects");
        Check(RefusedForDepth("{\"a\":" + NestedArrays(512) + "}"),
              "an object around 512 arrays counts as 513");
    });

    Test("the audit's 20 000 levels are refused, not descended", [] {
        Check(RefusedForDepth(NestedArrays(20000)), "20 000 arrays");
        Check(RefusedForDepth(NestedObjects(20000)), "20 000 objects");
    });

    Test("the deepest document allowed parses on a secondary thread", [] {
        // A std::thread has the platform's default stack, 512 KiB on macOS,
        // smaller than the main thread's; the value is built and destroyed
        // there.
        bool parsed = false;
        std::string error;
        std::thread([&] {
            std::string objects;
            parsed = Parses(NestedArrays(512), error) &&
                     Parses(NestedObjects(512), objects);
            if (error.empty()) error = objects;
        }).join();
        Check(parsed, "512 levels on a secondary thread: " + error);
    });

    Test("the MCP server answers the audit's ping with a parse error", [] {
        McpProjectBackend backend;
        McpServer server(backend);
        const std::string ping =
            "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\",\"params\":"
            "{\"x\":" +
            NestedArrays(20000) + "}}";
        std::string response;
        Check(server.HandleJsonRpc(ping, response), "the ping is answered");
        mcp_json::Value reply;
        std::string error;
        Check(mcp_json::Value::Parse(response, reply, error),
              "the answer is JSON: " + error);
        const mcp_json::Value* failure = reply.Find("error");
        const mcp_json::Value* code =
            failure != nullptr ? failure->Find("code") : nullptr;
        int64_t value = 0;
        Check(code != nullptr && code->AsInt64(value) && value == -32700,
              "with JSON-RPC's parse error: " + response);
        std::string plain;
        Check(
            server.HandleJsonRpc(
                "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}", plain) &&
                plain.find("\"result\"") != std::string::npos,
            "and still answers the next ping: " + plain);
    });

    return failures == 0 ? 0 : 1;
}
