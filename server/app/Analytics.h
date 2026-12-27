#ifndef WHIST_APP_ANALYTICS_H
#define WHIST_APP_ANALYTICS_H

#include "app/PageHeaders.h"

#include <string>
#include <string_view>

namespace whist
{

// What RYBBIT_SITE_ID and RYBBIT_SCRIPT_URL make of the web app's analytics.
struct Analytics
{
    // Off when both are empty. Unusable, which is off too, when they are anything but a site id and
    // the https address of Rybbit's script.js.
    enum class State { Off, On, Unusable };

    State state = State::Off;

    // The body of /analytics.json.
    std::string settings = "null";

    // The content-security-policy of every answer. It names Rybbit's origin only when on.
    std::string policy{contentSecurityPolicy};

    // The script's host, with its port if the address has one. Empty unless on.
    std::string host;
};

Analytics analyticsFrom(std::string_view siteId, std::string_view scriptUrl);

} // namespace whist

#endif
