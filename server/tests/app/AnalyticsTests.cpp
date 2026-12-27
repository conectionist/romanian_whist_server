#include "RawSocket.h"
#include "ServerProcess.h"
#include "TestSupport.h"

#include "app/Analytics.h"
#include "app/PageHeaders.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace std::chrono_literals;
using namespace whist;
using namespace whist::test;

namespace
{

const std::string scriptUrl = "https://rybbit.example.org/api/script.js";
const std::string onSettings = R"({"siteId":"abc-123_XY","scriptUrl":"https://rybbit.example.org/api/script.js"})";

// The policy with Rybbit's origin, written out whole, so that any other difference shows.
std::string policyWith(const std::string& origin)
{
    return "default-src 'self'; script-src 'self' " + origin +
           "; style-src 'self'; img-src 'self'; font-src 'self'; connect-src 'self' " + origin +
           "; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'";
}

std::size_t occurrences(const std::string& text, const std::string& part)
{
    std::size_t count = 0;
    for(std::size_t at = text.find(part) ; at != std::string::npos ; at = text.find(part, at + part.size()))
        count++;
    return count;
}

// The line of the log that holds `part`, or nothing.
std::string lineWith(const std::string& log, const std::string& part)
{
    const std::size_t at = log.find(part);
    if(at == std::string::npos)
        return {};
    const std::size_t start = log.rfind('\n', at) + 1;
    return log.substr(start, log.find('\n', at) - start);
}

// The real server with these variables in its environment, over a document root that holds an
// analytics.json of its own, as the web app's build does.
struct Server
{
    TempDir dir;
    std::uint16_t port = freePort();
    std::string config;
    std::unique_ptr<ServerProcess> process;

    explicit Server(const std::vector<std::string>& variables, const std::string& file = "null")
    {
        dir.write("index.html", "<!doctype html><title>test</title>\n");
        dir.write("assets/x.js", "export {};\n");
        dir.write("analytics.json", file);
        dir.write("config.json", R"({"port": )" + std::to_string(port) + R"(, "document_root": ")"
                                 + dir.path().string() + R"("})");
        config = (dir.path() / "config.json").string();
        process = std::make_unique<ServerProcess>(config, variables);

        // What the server says about analytics comes before this line.
        const bool listening = process->waitForLine("listening on ", 10s).has_value();
        INFO(process->log());
        REQUIRE(listening);
    }
};

} // namespace

TEST_CASE("With neither value analytics is off, and nothing else changes", "[analytics]")
{
    const Analytics analytics = analyticsFrom("", "");
    CHECK(analytics.state == Analytics::State::Off);
    CHECK(analytics.settings == "null");
    CHECK(analytics.policy == contentSecurityPolicy);
    CHECK(analytics.host.empty());
}

TEST_CASE("A site id and the address of a script turn analytics on", "[analytics]")
{
    struct Case
    {
        std::string url;
        std::string host;
    };

    for(const Case& test : std::vector<Case>{
            {scriptUrl, "rybbit.example.org"},
            {"https://rybbit.example.org/script.js", "rybbit.example.org"},
            {"https://rybbit.example.org:8443/api/script.js", "rybbit.example.org:8443"},
            {"https://Rybbit.Example.org/a/b.c~d_e-f//script.js", "Rybbit.Example.org"},
            {"https://127.0.0.1:3001/script.js", "127.0.0.1:3001"}})
    {
        CAPTURE(test.url);
        const Analytics analytics = analyticsFrom("abc-123_XY", test.url);
        CHECK(analytics.state == Analytics::State::On);
        CHECK(analytics.settings == R"({"siteId":"abc-123_XY","scriptUrl":")" + test.url + R"("})");
        CHECK(analytics.policy == policyWith("https://" + test.host));
        CHECK(analytics.host == test.host);
    }
}

TEST_CASE("Anything else is unusable, and the policy stays as it was", "[analytics]")
{
    std::vector<std::pair<std::string, std::string>> cases{{"abc", ""}, {"", scriptUrl}, {" ", " "}, {"", " "}};

    for(const char* id : {"two words", "\"abc\"", "'abc'", "abc ", " abc", "abc\n", "a.b", "a/b", "a;b", "\xc3\xa9"})
        cases.emplace_back(id, scriptUrl);

    for(const char* url : {"http://rybbit.example.org/api/script.js", "HTTPS://rybbit.example.org/api/script.js",
                           "rybbit.example.org/api/script.js", "//rybbit.example.org/api/script.js", "https://",
                           "https:///script.js", "https://rybbit.example.org", "https://rybbit.example.org/api",
                           "https://rybbit.example.org/api/script.js/", "https://rybbit.example.org/api/script.jsx",
                           "https://rybbit.example.org/api/notscript.js",
                           "https://rybbit.example.org/api/script.js?site=1",
                           "https://rybbit.example.org/api/script.js#x", "\"https://rybbit.example.org/api/script.js\"",
                           " https://rybbit.example.org/api/script.js", "https://rybbit.example.org/api/script.js ",
                           "https://rybbit.example.org/api/script.js\n", "https://rybbit.example.org/a b/script.js",
                           "https://rybbit.example.org/%41/script.js", "https://rybbit.example.org/;x/script.js",
                           "https://rybbit example.org/script.js", "https://a@rybbit.example.org/script.js",
                           "https://rybbit.example.org:/script.js", "https://rybbit.example.org:80a/script.js",
                           "https://[::1]/script.js"})
        cases.emplace_back("abc", url);

    for(const auto& [id, url] : cases)
    {
        CAPTURE(id, url);
        const Analytics analytics = analyticsFrom(id, url);
        CHECK(analytics.state == Analytics::State::Unusable);
        CHECK(analytics.settings == R"("invalid")");
        CHECK(analytics.policy == contentSecurityPolicy);
        CHECK(analytics.host.empty());
    }
}

TEST_CASE("A very long value is judged like any other", "[analytics]")
{
    const std::string many(1 << 20, 'a');

    CHECK(analyticsFrom(many, scriptUrl).state == Analytics::State::On);
    CHECK(analyticsFrom("abc", "https://rybbit.example.org/" + many + "/script.js").state == Analytics::State::On);
    CHECK(analyticsFrom("abc", "https://" + many).state == Analytics::State::Unusable);
    CHECK(analyticsFrom("abc", "https://rybbit.example.org/" + many).state == Analytics::State::Unusable);
    CHECK(analyticsFrom(many + " ", scriptUrl).state == Analytics::State::Unusable);
}

TEST_CASE("A server given the settings answers with them and allows Rybbit on every answer", "[analytics][process]")
{
    Server server({"RYBBIT_SITE_ID=abc-123_XY", "RYBBIT_SCRIPT_URL=" + scriptUrl});
    const std::string policy = policyWith("https://rybbit.example.org");

    // The document root's analytics.json holds null, and the route wins over it.
    const auto [result, response] = fetch(server.port, "/analytics.json");
    REQUIRE(result == drogon::ReqResult::Ok);
    CHECK(response->statusCode() == drogon::k200OK);
    CHECK(response->contentType() == drogon::CT_APPLICATION_JSON);
    CHECK(std::string(response->body()) == onSettings);
    CHECK(response->getHeader("Cache-Control") == "no-cache");
    CHECK(response->getHeader("X-Content-Type-Options") == "nosniff");
    CHECK(response->getHeader("Referrer-Policy") == "no-referrer");

    // Files, routes, a missing file, a dot path, a method a route does not take.
    for(const auto& [path, method] : std::vector<std::pair<std::string, drogon::HttpMethod>>{
            {"/", drogon::Get}, {"/index.html", drogon::Get}, {"/assets/x.js", drogon::Get},
            {"/analytics.json", drogon::Get}, {"/version", drogon::Get}, {"/health", drogon::Get},
            {"/t/K7QM4P", drogon::Get}, {"/nothing.js", drogon::Get}, {"/.git/config", drogon::Get},
            {"/version", drogon::Post}})
    {
        CAPTURE(path, method);
        const auto [fetched, answer] = fetch(server.port, path, {}, method);
        REQUIRE(fetched == drogon::ReqResult::Ok);
        CHECK(answer->getHeader("Content-Security-Policy") == policy);
    }

    const auto [first, fresh] = fetch(server.port, "/index.html");
    REQUIRE(first == drogon::ReqResult::Ok);
    const auto [second, again] =
        fetch(server.port, "/index.html", {{"If-Modified-Since", fresh->getHeader("Last-Modified")}});
    REQUIRE(second == drogon::ReqResult::Ok);
    CHECK(again->statusCode() == drogon::k304NotModified);
    CHECK(again->getHeader("Content-Security-Policy") == policy);

    // The WebSocket's 101, and its refusal of a path that is not the game's. Drogon writes a close
    // frame after the refusal, which a client of its own would take for a second answer.
    const std::string header = "content-security-policy: " + policy + "\r\n";
    const RawSocket socket(server.port);
    CHECK(socket.handshake().find(header) != std::string::npos);

    const std::string refused = rawRequest(server.port,
        "GET /nothing HTTP/1.1\r\nHost: test\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
    CHECK(refused.starts_with("HTTP/1.1 404"));
    CHECK(refused.find(header) != std::string::npos);

    server.process->stopAndReadLog();
    const std::string& log = server.process->log();
    INFO(log);
    CHECK(occurrences(log, "analytics") == 1);
    CHECK(lineWith(log, "analytics on: Rybbit at rybbit.example.org").find(" INFO ") != std::string::npos);
    CHECK(occurrences(log, " WARN ") == 0);
}

TEST_CASE("A server with empty settings, or none, says nothing of analytics", "[analytics][process]")
{
    for(const std::vector<std::string>& variables : std::vector<std::vector<std::string>>{
            {}, {"RYBBIT_SITE_ID=", "RYBBIT_SCRIPT_URL="}})
    {
        CAPTURE(variables.size());
        Server server(variables, R"("from the file")");

        const auto [result, response] = fetch(server.port, "/analytics.json");
        REQUIRE(result == drogon::ReqResult::Ok);
        CHECK(response->statusCode() == drogon::k200OK);
        CHECK(std::string(response->body()) == "null");
        CHECK(response->getHeader("Content-Security-Policy") == contentSecurityPolicy);

        server.process->stopAndReadLog();
        const std::string& log = server.process->log();
        INFO(log);
        CHECK(log.find("analytics") == std::string::npos);
        CHECK(log.find("RYBBIT") == std::string::npos);
        CHECK(occurrences(log, " WARN ") == 0);
    }
}

TEST_CASE("Unusable settings leave the server as it was, healthy, with one warning", "[analytics][process]")
{
    const std::vector<std::string> variables{"RYBBIT_SITE_ID=abc",
                                             "RYBBIT_SCRIPT_URL=http://rybbit.example.org/api/script.js"};
    Server server(variables);

    const auto [result, response] = fetch(server.port, "/analytics.json");
    REQUIRE(result == drogon::ReqResult::Ok);
    CHECK(response->statusCode() == drogon::k200OK);
    CHECK(std::string(response->body()) == R"("invalid")");
    CHECK(response->getHeader("Content-Security-Policy") == contentSecurityPolicy);

    const auto [second, health] = fetch(server.port, "/health");
    REQUIRE(second == drogon::ReqResult::Ok);
    CHECK(health->statusCode() == drogon::k200OK);

    const RunResult check = runServer({"--health-check", "--config", server.config}, variables);
    CHECK(check.status == 0);
    CHECK(check.output == "ok\n");

    server.process->stopAndReadLog();
    const std::string& log = server.process->log();
    INFO(log);
    CHECK(occurrences(log, " WARN ") == 1);
    CHECK(occurrences(log, "RYBBIT_SITE_ID") == 1);
    const std::string warning = lineWith(log, "RYBBIT_SITE_ID");
    CHECK(warning.find(" WARN ") != std::string::npos);
    CHECK(warning.find("analytics off") != std::string::npos);
    CHECK(warning.find("RYBBIT_SCRIPT_URL") != std::string::npos);

    // The values are not repeated.
    CHECK(log.find("rybbit.example.org") == std::string::npos);
}
