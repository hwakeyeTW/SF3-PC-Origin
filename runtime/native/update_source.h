#pragma once
#include "update.h"

// The production transport uses these same policy checks, also exercised offline.
bool update_request_allowed(const std::string& url);
bool update_redirect_allowed(const std::string& original, const std::string& next);
