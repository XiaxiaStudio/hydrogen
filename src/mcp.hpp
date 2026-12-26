#pragma once

// `hydrogen mcp` — a small stdio Model Context Protocol (MCP) server.
// Transport: newline-delimited JSON-RPC 2.0 on stdin/stdout (MCP stdio).
// Tools wrap the compiler CLI (check/build/run/test/fmt/doc/doctor) and the
// offline explain tables; resources expose repository docs when the compiler
// runs from a source checkout.

#include "common.hpp"
#include "explain.hpp"
#include "hjson.hpp"

#include <chrono>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace mcp {

using Json = h::Json;

inline Json jstr(const std::string& s) { return Json::make_string(s); }
inline Json jint(int64_t v) { return Json::make_int(v); }
inline Json jbool(bool v) { return Json::make_bool(v); }
inline Json jnull() { return Json::make_null(); }
inline Json jobj(std::initializer_list<std::pair<const std::string, Json>> items) {
    std::unordered_map<std::string, Json> m;
    for (auto& kv : items) m[kv.first] = kv.second;
    return Json::make_object(std::move(m));
}
inline Json jarrv(std::vector<Json> items) { return Json::make_array(std::move(items)); }

inline std::optional<Json> jget(const Json& j, const std::string& key) {
    auto o = j.get(key);
    if (o.is_some()) return o.unwrap();
    return std::nullopt;
}
inline std::string jstrOr(const Json& j, const std::string& key, const std::string& def = "") {
    auto v = jget(j, key);
    if (!v) return def;
    auto s = v->as_string();
    return s.is_some() ? s.unwrap() : def;
}
inline bool jboolOr(const Json& j, const std::string& key, bool def = false) {
    auto v = jget(j, key);
    if (!v) return def;
    auto b = v->as_bool();
    return b.is_some() ? b.unwrap() : def;
}
inline int64_t jintOr(const Json& j, const std::string& key, int64_t def = 0) {
    auto v = jget(j, key);
    if (!v) return def;
    auto n = v->as_int();
    return n.is_some() ? n.unwrap() : def;
}

inline std::string selfExe() {
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !p.empty()) return p.string();
    return "hydrogen";
}

// Run this compiler binary with args, capturing stdout/stderr and enforcing a timeout.
inline int runSelfCapture(const std::vector<std::string>& args, std::string& out, std::string& err,
                          int timeoutMs) {
    std::string self = selfExe();
    int op[2], ep[2];
    if (pipe(op) != 0) return 127;
    if (pipe(ep) != 0) {
        close(op[0]);
        close(op[1]);
        return 127;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(op[0]);
        close(op[1]);
        close(ep[0]);
        close(ep[1]);
        return 127;
    }
    if (pid == 0) {
        dup2(op[1], 1);
        dup2(ep[1], 2);
        close(op[0]);
        close(op[1]);
        close(ep[0]);
        close(ep[1]);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(self.c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execv(self.c_str(), argv.data());
        _exit(127);
    }
    close(op[1]);
    close(ep[1]);
    bool oc = false, ec = false, killed = false;
    auto start = std::chrono::steady_clock::now();
    while (!(oc && ec)) {
        struct pollfd fds[2];
        int nfds = 0;
        int oi = -1;
        if (!oc) {
            oi = nfds;
            fds[nfds].fd = op[0];
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            ++nfds;
        }
        if (!ec) {
            fds[nfds].fd = ep[0];
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            ++nfds;
        }
        int pr = poll(fds, nfds, 50);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start)
                          .count();
            if (!killed && timeoutMs > 0 && ms > timeoutMs) {
                kill(pid, SIGKILL);
                killed = true;
            }
            continue;
        }
        char buf[4096];
        for (int i = 0; i < nfds; ++i) {
            if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                int toOut = (i == oi);
                int fd = fds[i].fd;
                ssize_t n = read(fd, buf, sizeof buf);
                if (n > 0) {
                    (toOut ? out : err).append(buf, (size_t)n);
                } else if (n == 0) {
                    close(fd);
                    if (toOut) oc = true;
                    else ec = true;
                }
            }
        }
    }
    if (!oc) close(op[0]);
    if (!ec) close(ep[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (killed) {
        err += "\n[hydrogen mcp: command timed out after " + std::to_string(timeoutMs) +
               " ms and was killed]";
        return 124;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

inline std::vector<std::string> strArrayArg(const Json& args, const std::string& key) {
    std::vector<std::string> out;
    auto v = jget(args, key);
    if (!v) return out;
    auto a = v->as_array();
    if (!a.is_some()) return out;
    for (const auto& e : a.unwrap()) {
        auto s = e.as_string();
        if (s.is_some()) out.push_back(s.unwrap());
    }
    return out;
}

inline Json schemaObject(std::initializer_list<std::pair<const std::string, Json>> props,
                         std::vector<std::string> required, bool allowExtra = false) {
    std::unordered_map<std::string, Json> p;
    for (auto& kv : props) p[kv.first] = kv.second;
    std::vector<Json> req;
    for (auto& r : required) req.push_back(jstr(r));
    if (allowExtra) {
        return jobj({{"type", jstr("object")},
                     {"properties", Json::make_object(p)},
                     {"required", jarrv(req)}});
    }
    return jobj({{"type", jstr("object")},
                 {"properties", Json::make_object(p)},
                 {"required", jarrv(req)},
                 {"additionalProperties", jbool(false)}});
}

inline Json propString(const std::string& desc) {
    return jobj({{"type", jstr("string")}, {"description", jstr(desc)}});
}
inline Json propBool(const std::string& desc) {
    return jobj({{"type", jstr("boolean")}, {"description", jstr(desc)}});
}
inline Json propStringArray(const std::string& desc) {
    return jobj({{"type", jstr("array")},
                 {"items", jobj({{"type", jstr("string")}})},
                 {"description", jstr(desc)}});
}

inline Json toolsList() {
    std::vector<Json> tools;
    tools.push_back(jobj({
        {"name", jstr("hydrogen_check")},
        {"description", jstr("Type-check a .hydro file (no codegen). Returns compiler diagnostics; use parse JSON lines from stderr when --message-format=json is used.")},
        {"inputSchema", schemaObject({{"path", propString("Path to the .hydro file")},
                                      {"target", propString("Optional target: auto|aarch64-linux|x86_64-linux|x86_64-windows")}},
                                     {"path"})},
    }));
    tools.push_back(jobj({
        {"name", jstr("hydrogen_build")},
        {"description", jstr("Compile a .hydro file to a native executable. Optional output path (-o) and target.")},
        {"inputSchema", schemaObject({{"path", propString("Path to the .hydro file")},
                                      {"output", propString("Output executable path (optional)")},
                                      {"target", propString("Optional target")}},
                                     {"path"})},
    }));
    tools.push_back(jobj({
        {"name", jstr("hydrogen_run")},
        {"description", jstr("Compile and run a .hydro program. Args after -- are passed to the program. 30s timeout.")},
        {"inputSchema", schemaObject({{"path", propString("Path to the .hydro file")},
                                      {"args", propStringArray("Arguments passed to the program")},
                                      {"target", propString("Optional target")}},
                                     {"path"})},
    }));
    tools.push_back(jobj({
        {"name", jstr("hydrogen_test")},
        {"description", jstr("Run test \"name\" { ... } blocks in a file or directory (native test mode).")},
        {"inputSchema", schemaObject({{"path", propString("File or directory (optional; default current project)")},
                                      {"target", propString("Optional target")}},
                                     {})},
    }));
    tools.push_back(jobj({
        {"name", jstr("hydrogen_fmt")},
        {"description", jstr("Format a .hydro file/directory in place, or check formatting with check=true.")},
        {"inputSchema", schemaObject({{"path", propString("File or directory to format")},
                                      {"check", propBool("Only check (do not modify files)")}},
                                     {"path"})},
    }));
    tools.push_back(jobj({
        {"name", jstr("hydrogen_explain")},
        {"description", jstr("Offline explanation for a diagnostic code (e.g. H0200) or topic (mutability, value-semantics, strings, memory, closures, match, option-result, testing, modules, ffi, gui, agent).")},
        {"inputSchema", schemaObject({{"query", propString("Diagnostic code or topic name")}}, {"query"})},
    }));
    tools.push_back(jobj({
        {"name", jstr("hydrogen_doc")},
        {"description", jstr("Generate documentation from /// doc comments for a file/directory (default: current project) as markdown or JSON.")},
        {"inputSchema", schemaObject({{"path", propString("Optional file or directory")},
                                      {"format", propString("markdown or json (default json)")}},
                                     {})},
    }));
    tools.push_back(jobj({
        {"name", jstr("hydrogen_doctor")},
        {"description", jstr("Report compiler environment: host, default target, project detection, PATH, tools.")},
        {"inputSchema", schemaObject({}, {})},
    }));
    return jobj({{"tools", jarrv(tools)}});
}

inline std::string findRepoRoot() {
    const char* env = std::getenv("HYDROGEN_HOME");
    std::error_code ec;
    if (env && *env && std::filesystem::exists(std::filesystem::path(env) / "docs" / "SPEC.md", ec))
        return env;
    std::filesystem::path dir = std::filesystem::path(selfExe()).parent_path();
    for (int i = 0; i < 4 && !dir.empty(); ++i) {
        if (std::filesystem::exists(dir / "docs" / "SPEC.md", ec) &&
            std::filesystem::exists(dir / "src" / "main.cpp", ec)) {
            return dir.string();
        }
        auto parent = dir.parent_path();
        if (parent == dir) break;
        dir = parent;
    }
    return "";
}

struct ResourceDef {
    const char* uri;
    const char* relPath;
    const char* name;
    const char* desc;
};

inline const std::vector<ResourceDef>& resourceDefs() {
    static const std::vector<ResourceDef> defs = {
        {"hydrogen://AGENTS.md", "AGENTS.md", "AGENTS.md", "Repository guide for coding agents"},
        {"hydrogen://docs/llm/cheatsheet.md", "docs/llm/cheatsheet.md", "H cheatsheet", "Compact language and CLI reference"},
        {"hydrogen://docs/llm/errors.md", "docs/llm/errors.md", "Common errors", "Common compiler/runtime errors and fixes"},
        {"hydrogen://docs/learn/README.md", "docs/learn/README.md", "Learn H", "Graduated tutorial index"},
        {"hydrogen://docs/DIAGNOSTICS.md", "docs/DIAGNOSTICS.md", "Diagnostics", "Diagnostic codes and JSON format"},
        {"hydrogen://docs/AGENT_EVAL.md", "docs/AGENT_EVAL.md", "Agent evaluation", "Agent eval tasks and protocol"},
        {"hydrogen://docs/SPEC.md", "docs/SPEC.md", "Language spec", "Full H language specification"},
        {"hydrogen://docs/STDLIB.md", "docs/STDLIB.md", "Standard library", "Pure-H stdlib modules"},
        {"hydrogen://README.md", "README.md", "README", "Project overview and quick start"},
    };
    return defs;
}

inline void sendLine(const Json& j) {
    std::cout << h::json_stringify(j) << "\n" << std::flush;
}

inline std::string textResult(int rc, const std::string& out, const std::string& err) {
    std::string text = "exit_code: " + std::to_string(rc) + "\n";
    if (!out.empty()) text += "stdout:\n" + out;
    if (!out.empty() && out.back() != '\n') text += "\n";
    if (!err.empty()) text += "stderr:\n" + err;
    return text;
}

inline int runMcpServer() {
    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        auto parsed = h::json_parse(line);
        if (!parsed.is_ok()) {
            sendLine(jobj({{"jsonrpc", jstr("2.0")},
                           {"id", jnull()},
                           {"error", jobj({{"code", jint(-32700)}, {"message", jstr("parse error")}})}}));
            continue;
        }
        Json msg = parsed.unwrap();
        std::string method = jstrOr(msg, "method");
        auto idOpt = jget(msg, "id");
        bool hasId = idOpt && !idOpt->is_null();
        Json id = hasId ? *idOpt : jnull();
        Json params = jnull();
        if (auto p = jget(msg, "params")) params = *p;

        auto sendResult = [&](const Json& result) {
            if (!hasId) return;
            sendLine(jobj({{"jsonrpc", jstr("2.0")}, {"id", id}, {"result", result}}));
        };
        auto sendError = [&](int code, const std::string& message) {
            if (!hasId) return;
            sendLine(jobj({{"jsonrpc", jstr("2.0")},
                           {"id", id},
                           {"error", jobj({{"code", jint(code)}, {"message", jstr(message)}})}}));
        };

        try {
            if (method == "initialize") {
                std::string proto = jstrOr(params, "protocolVersion", "2025-03-26");
                sendResult(jobj({
                    {"protocolVersion", jstr(proto)},
                    {"capabilities", jobj({{"tools", jobj({{"listChanged", jbool(false)}})},
                                           {"resources", jobj({{"subscribe", jbool(false)}, {"listChanged", jbool(false)}})}})},
                    {"serverInfo", jobj({{"name", jstr("hydrogen")}, {"version", jstr("1.1.0")}})},
                    {"instructions", jstr("Hydrogen (H) compiler tools. Start with hydrogen_explain / resources (AGENTS.md, cheatsheet) and use hydrogen_check/run/test; diagnostics are also available as JSON lines.")},
                }));
            } else if (method == "notifications/initialized") {
                // notification: no response
            } else if (method == "ping") {
                sendResult(jobj({}));
            } else if (method == "tools/list") {
                sendResult(toolsList());
            } else if (method == "resources/list") {
                std::string root = findRepoRoot();
                std::vector<Json> rs;
                if (!root.empty()) {
                    std::error_code ec;
                    for (const auto& r : resourceDefs()) {
                        if (std::filesystem::exists(std::filesystem::path(root) / r.relPath, ec)) {
                            rs.push_back(jobj({{"uri", jstr(r.uri)},
                                               {"name", jstr(r.name)},
                                               {"description", jstr(r.desc)},
                                               {"mimeType", jstr("text/markdown")}}));
                        }
                    }
                }
                sendResult(jobj({{"resources", jarrv(rs)}}));
            } else if (method == "resources/templates/list") {
                sendResult(jobj({{"resourceTemplates", jarrv({})}}));
            } else if (method == "resources/read") {
                std::string uri = jstrOr(params, "uri");
                std::string root = findRepoRoot();
                bool found = false;
                if (!root.empty()) {
                    std::error_code ec;
                    for (const auto& r : resourceDefs()) {
                        if (uri == r.uri) {
                            auto path = std::filesystem::path(root) / r.relPath;
                            if (std::filesystem::exists(path, ec)) {
                                try {
                                    std::string text = readFileText(path.string());
                                    sendResult(jobj({{"contents", jarrv({jobj({{"uri", jstr(uri)},
                                                                                 {"mimeType", jstr("text/markdown")},
                                                                                 {"text", jstr(text)}})})}}));
                                    found = true;
                                } catch (...) {
                                }
                            }
                            break;
                        }
                    }
                }
                if (!found) sendError(-32002, "resource not found: " + uri);
            } else if (method == "prompts/list") {
                sendResult(jobj({{"prompts", jarrv({})}}));
            } else if (method == "tools/call") {
                std::string name = jstrOr(params, "name");
                Json args = jnull();
                if (auto a = jget(params, "arguments")) args = *a;
                std::vector<std::string> argv;
                int timeoutMs = 60000;
                bool directExplain = false;
                std::string explainText;
                bool okTool = true;
                if (name == "hydrogen_check") {
                    argv = {"check", jstrOr(args, "path")};
                    std::string target = jstrOr(args, "target");
                    if (!target.empty()) {
                        argv.push_back("--target=" + target);
                    }
                    argv.push_back("--message-format=json");
                } else if (name == "hydrogen_build") {
                    argv = {"build", jstrOr(args, "path"), "--message-format=json"};
                    std::string output = jstrOr(args, "output");
                    if (!output.empty()) {
                        argv.push_back("-o");
                        argv.push_back(output);
                    }
                    std::string target = jstrOr(args, "target");
                    if (!target.empty()) argv.push_back("--target=" + target);
                } else if (name == "hydrogen_run") {
                    argv = {"run", jstrOr(args, "path"), "--message-format=json"};
                    std::string target = jstrOr(args, "target");
                    if (!target.empty()) argv.push_back("--target=" + target);
                    argv.push_back("--");
                    for (const auto& a : strArrayArg(args, "args")) argv.push_back(a);
                    timeoutMs = 30000;
                } else if (name == "hydrogen_test") {
                    argv = {"test"};
                    std::string path = jstrOr(args, "path");
                    if (!path.empty()) argv.push_back(path);
                    std::string target = jstrOr(args, "target");
                    if (!target.empty()) argv.push_back("--target=" + target);
                    argv.push_back("--message-format=json");
                    timeoutMs = 120000;
                } else if (name == "hydrogen_fmt") {
                    argv = {"fmt"};
                    if (jboolOr(args, "check")) argv.push_back("--check");
                    argv.push_back(jstrOr(args, "path"));
                    timeoutMs = 30000;
                } else if (name == "hydrogen_doc") {
                    argv = {"doc", "--format=" + (jstrOr(args, "format", "json"))};
                    std::string path = jstrOr(args, "path");
                    if (!path.empty()) argv.push_back(path);
                } else if (name == "hydrogen_doctor") {
                    argv = {"doctor"};
                } else if (name == "hydrogen_explain") {
                    directExplain = true;
                    std::string q = jstrOr(args, "query");
                    if (const ExplainCodeEntry* c = findExplainCode(q)) {
                        explainText = std::string(c->code) + " - " + c->title + "\n\n" + c->text;
                    } else if (const ExplainTopicEntry* t = findExplainTopic(q)) {
                        explainText = t->text;
                    } else {
                        explainText = "unknown diagnostic code or topic: " + q;
                        okTool = false;
                    }
                } else {
                    sendError(-32602, "unknown tool: " + name);
                    okTool = false;
                }
                if (okTool) {
                    if (directExplain) {
                        sendResult(jobj({{"content", jarrv({jobj({{"type", jstr("text")}, {"text", jstr(explainText)}})})},
                                         {"isError", jbool(false)}}));
                    } else {
                        std::string out, err;
                        int rc = runSelfCapture(argv, out, err, timeoutMs);
                        sendResult(jobj({{"content", jarrv({jobj({{"type", jstr("text")}, {"text", jstr(textResult(rc, out, err))}})})},
                                         {"isError", jbool(rc != 0)}}));
                    }
                }
            } else {
                sendError(-32601, "method not found: " + method);
            }
        } catch (const std::exception& e) {
            sendError(-32603, std::string("internal error: ") + e.what());
        }
    }
    return 0;
}

}  // namespace mcp
