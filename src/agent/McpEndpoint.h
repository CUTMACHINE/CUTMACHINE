#pragma once

// AX1 -- docs/roadmap/AX-2026-09.md. An agent edits the project the app has
// open, in the app, while the editor watches.
//
// Until this existed, the MCP server Claude Code starts from `.mcp.json`
// (`--mcp-serve --stdio`) and the app excluded each other: the server takes
// the project's session lock, and the app refuses a locked project. Every
// run of the bench was edited out of sight and judged on its export; the
// editor's own notes on it came back as markers placed in another editor.
//
// Two halves, both plain POSIX and C++:
//
//   - McpEndpoint, in the app: the same McpServer the stdio transport runs,
//     over the app's own backend, listening on a Unix socket. The socket
//     lives in a directory only this user can enter (sockets cannot be
//     created on the exFAT volumes projects often sit on), and its path is
//     written into the project's session lock directory, so it is announced
//     exactly as long as the app holds the lock.
//
//   - ServeMcpStdio, in the server Claude Code spawns: McpServer::ServeStdio,
//     until open_project names a project whose lock announces an endpoint.
//     From then on it relays every message to the app, byte for byte, and
//     answers with what the app answers. Nothing changes for the client: the
//     same `.mcp.json`, the same catalog, the same session semantics (tasks,
//     idempotency keys, revisions), held by the app's server. PROFIL-2026-11
//     PF1 -- except under a profile (McpToolProfiles.h): the stdio server
//     then answers initialize, tools/list and a call outside the profile
//     itself, since the app serves the whole catalog.
//
// Authority is the same as over stdio: whoever can reach the socket edits
// the project, and only this user can reach it.

#include "AgentEvent.h"
#include "Json.h"
#include "McpBackend.h"
#include "McpServer.h"
#include "McpTools.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// PRD25 -- docs/roadmap/DIALOGUE-2026-10.md (D3). The clips a tool's answer
// says it touched, read from its `delta` (DocumentDelta.h): counted, and
// named but for those a ripple shifted, which a delta states as rules
// rather than clip by clip.

// `delta` as a tool's answer holds it (SerializeDocumentDelta). What is not
// shaped like a delta counts nothing.
McpDeltaSummary SummarizeMcpDelta(const mcp_json::Value& delta);

// Where an app holding `projectPath` (a resolved project file,
// ResolveMcpProjectPath) names its endpoint: a file in the session lock
// directory, which the lock's release removes with it.
std::string McpEndpointFilePath(const std::string& projectPath);

// The socket an app announces for `projectPath`, when there is one to try.
bool FindMcpAppEndpoint(const std::string& projectPath,
                        std::string& socketPath);

// A path for a new endpoint socket named `name`, in a directory created for
// this user alone (0700, owned by the caller; refused otherwise). Short:
// a Unix socket path holds 104 bytes on macOS.
bool PrepareMcpSocketPath(const std::string& name, std::string& socketPath,
                          std::string& error);

class McpEndpoint {
public:
    // Does not take ownership of `backend`; it must outlive the endpoint.
    explicit McpEndpoint(McpBackend& backend);
    ~McpEndpoint();
    McpEndpoint(const McpEndpoint&) = delete;
    McpEndpoint& operator=(const McpEndpoint&) = delete;

    // Listens on `socketPath` (0600). Connections are served one message at
    // a time across all of them. Task waits release that request lock;
    // another connection can read, edit or cancel while a poll waits.
    // Dispatch and observer bookkeeping remain serialized. #423 -- each
    // connection is read on a thread of its own meanwhile: a cancellation
    // reaches the call it names while that call runs (McpRequest.h), and a
    // request cancelled before its turn is answered without being run. A
    // call's progress is written to a connection only once it said it
    // forwards notifications (the relay's first line).
    bool Start(const std::string& socketPath, std::string& error);
    // Writes the socket path into `projectPath`'s lock directory.
    bool Announce(const std::string& projectPath, std::string& error);

    // Stops listening, removes the socket and the announcement, ends every
    // connection and waits for their threads.
    void Stop();
    // The same without waiting. For the app quitting: a connection may be
    // blocked handing a call to the main thread, the very thread quitting,
    // and the process ends right after. The endpoint must then never be
    // destroyed.
    void Abandon();

    bool IsRunning() const { return running_.load(); }
    const std::string& SocketPath() const { return socket_path_; }
    McpServer& Server() { return server_; }

    // What the app shows of an agent at work: a connection opening (with
    // its first message) or closing, and each tool call once answered.
    // Called on the connection's thread.
    using Event = AgentEvent;
    void SetObserver(std::function<void(const Event&)> observer);

private:
    void AcceptLoop();
    void Serve(int connection, uint64_t id);
    void Notify(const Event& event);
    void Shutdown(bool join);
    // PRD25 -- the server's ToolCallObserver: one event for each call the
    // request being served answered (serve_mutex_ held).
    void RecordToolCall(const std::string& tool, McpToolClass toolClass,
                        const mcp_json::Value& arguments,
                        const McpToolCallOutcome& outcome);

    McpBackend& backend_;
    McpServer server_;
    std::mutex serve_mutex_;
    std::mutex state_mutex_;
    std::vector<int> connections_;
    std::vector<std::thread> threads_;
    std::function<void(const Event&)> observer_;
    std::atomic<int> listen_fd_{-1};
    std::atomic_bool running_{false};
    std::thread accept_thread_;
    std::string socket_path_;
    std::string endpoint_file_;
    std::atomic<uint64_t> last_connection_{0};
    // PRD25 -- held under serve_mutex_: the request being served, what its
    // calls gave, and the revision of the last answer.
    uint64_t serving_connection_ = 0;
    std::string serving_shown_timeline_;
    std::vector<Event> serving_calls_;
    std::string last_revision_;
};

// The server Claude Code spawns: McpServer::ServeStdio(input, output), which
// becomes a relay to the app as soon as `startupProject` (when given) or an
// open_project call names a project the app announces an endpoint for. When
// the app goes away mid-session, the call in flight is answered with an
// `AppClosed` refusal and the server serves locally again: open_project then
// opens the project here, the app's lock being gone. #423 -- as
// ServeStdio, it reads its client on a thread of its own: a cancellation
// goes to the app at once, the app's notifications (a call's progress) go
// to the client as they come, and the answer to a cancelled call is read
// and dropped. Returns as ServeStdio.
int ServeMcpStdio(McpServer& server, std::FILE* input, std::FILE* output,
                  const std::string& startupProject = {});
