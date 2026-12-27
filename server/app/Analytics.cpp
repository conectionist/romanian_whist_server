#include "app/Analytics.h"

#include <algorithm>
#include <optional>

namespace whist
{

namespace
{

// The values are matched by hand: std::regex recurses as it matches, and a long value would overflow
// the stack. std::isalnum would follow the locale.
bool isLetterOrDigit(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool isHostCharacter(char c)
{
    return isLetterOrDigit(c) || c == '.' || c == '-';
}

bool isPathCharacter(char c)
{
    return isLetterOrDigit(c) || c == '.' || c == '_' || c == '~' || c == '/' || c == '-';
}

bool isSiteId(std::string_view text)
{
    return !text.empty()
        && std::ranges::all_of(text, [](char c) { return isLetterOrDigit(c) || c == '_' || c == '-'; });
}

// The origin, as written, of https://host[:port][/path]/script.js, or nothing for any other text.
std::optional<std::string_view> originOfScript(std::string_view url)
{
    constexpr std::string_view scheme = "https://";
    if(!url.starts_with(scheme))
        return std::nullopt;

    std::size_t at = scheme.size();
    const auto skip = [&](bool (*accepts)(char))
    {
        const std::size_t from = at;
        while(at < url.size() && accepts(url[at]))
            at++;
        return at > from;
    };

    if(!skip(isHostCharacter))
        return std::nullopt;
    if(at < url.size() && url[at] == ':')
    {
        at++;
        if(!skip(isDigit))
            return std::nullopt;
    }

    const std::string_view path = url.substr(at);
    if(!path.starts_with('/') || !path.ends_with("/script.js") || !std::ranges::all_of(path, isPathCharacter))
        return std::nullopt;
    return url.substr(0, at);
}

// The policy with the origin allowed for the script and for what the script sends.
std::string policyAllowing(std::string_view origin)
{
    constexpr std::string_view scripts = "script-src 'self'";
    constexpr std::string_view requests = "connect-src 'self'";
    static_assert(contentSecurityPolicy.find(scripts) != std::string_view::npos);
    static_assert(contentSecurityPolicy.find(requests) != std::string_view::npos);

    std::string policy{contentSecurityPolicy};
    for(const std::string_view directive : {scripts, requests})
        policy.insert(policy.find(directive) + directive.size(), " " + std::string(origin));
    return policy;
}

} // namespace

Analytics analyticsFrom(std::string_view siteId, std::string_view scriptUrl)
{
    Analytics analytics;
    if(siteId.empty() && scriptUrl.empty())
        return analytics;

    const std::optional<std::string_view> origin = originOfScript(scriptUrl);
    if(!isSiteId(siteId) || !origin)
    {
        analytics.state = Analytics::State::Unusable;
        analytics.settings = R"("invalid")";
        return analytics;
    }

    analytics.state = Analytics::State::On;
    // Written by hand: the id comes first, and jsoncpp would sort the keys. Neither value can hold a
    // character that JSON escapes.
    analytics.settings = R"({"siteId":")" + std::string(siteId) + R"(","scriptUrl":")" + std::string(scriptUrl)
                         + R"("})";
    analytics.policy = policyAllowing(*origin);
    analytics.host = origin->substr(std::string_view("https://").size());
    return analytics;
}

} // namespace whist
