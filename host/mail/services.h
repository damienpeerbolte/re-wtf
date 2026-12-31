#pragma once

#include "oauth.h"
#include "source.h"

// Calendars, contacts and tasks at Microsoft (Graph) and Google.
std::unique_ptr<Source> openService(HANDLE stop, std::shared_ptr<oauth::Access> access);
