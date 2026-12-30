#pragma once

#include "settings.h"

#include <optional>
#include <string>
#include <vector>

// Main thread only.

// Reloads the favorites shown in every "MPD Favorites" panel.
void refresh_panels();

// Copies songs of the MPD server to a foobar2000 playlist, and starts playing one of them if `play` is its index.
void open_in_playlist(const std::vector<std::string>& uris, const Settings& settings, std::optional<size_t> play);
