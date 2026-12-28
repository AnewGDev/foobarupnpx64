#pragma once

#include "mpd_client.h"

#include <string>

struct Settings {
    std::string host;
    uint16_t port = 6600;
    std::string password;
    std::string playlist = "Favoris";
    std::string music_folder;

    bool operator==(const Settings&) const = default;

    mpd::ServerConfig server() const {
        mpd::ServerConfig config;
        config.host = host;
        config.port = port;
        config.password = password;
        return config;
    }

    static Settings load();
    void save() const;
};
