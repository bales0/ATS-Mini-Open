#pragma once

#include "../../third_party/ft8_lib/ft8/message.h"

#include <cstring>
#include <string_view>

namespace ats {

struct StationFields {
    char sender[12]{};
    char grid[9]{};
    char report[8]{};
};

inline bool stationCall(std::string_view call) {
    if (call.size() < 3 || call.size() >= sizeof(StationFields::sender)) return false;
    const auto suffix = call.find('-');
    if (suffix != std::string_view::npos) {
        const auto ssid = call.substr(suffix + 1);
        if (ssid.empty() || ssid.size() > 2 || ssid.find_first_not_of("0123456789") != std::string_view::npos ||
            (ssid.size() == 2 && (ssid[0] != '1' || ssid[1] > '5'))) return false;
        call = call.substr(0, suffix);
        if (call.size() < 3 || call.find('/') != std::string_view::npos) return false;
    }
    bool letter = false, number = false;
    for (char c : call) {
        if (c >= 'A' && c <= 'Z') letter = true;
        else if (c >= '0' && c <= '9') number = true;
        else if (c != '/') return false;
    }
    return letter && number && call.front() != '/' && call.back() != '/' &&
           call.find("//") == std::string_view::npos;
}

template<std::size_t N>
inline void stationField(char (&field)[N], std::string_view value) {
    if (value.empty() || value.size() >= N) return;
    std::memcpy(field, value.data(), value.size());
    field[value.size()] = 0;
}

inline void ftxStationFields(StationFields& station, const char* text, const ftx_message_offsets_t& fields) {
    auto token = [](const char* start) { return std::string_view(start, std::strcspn(start, " ")); };
    if (fields.offsets[1] >= 0 && fields.types[1] == FTX_FIELD_CALL) {
        const auto call = token(text + fields.offsets[1]);
        if (stationCall(call)) stationField(station.sender, call);
    }
    if (fields.offsets[2] >= 0) {
        const char* extra = text + fields.offsets[2];
        if (fields.types[2] == FTX_FIELD_GRID) {
            const auto grid = token(std::strncmp(extra, "R ", 2) == 0 ? extra + 2 : extra);
            // In an addressed exchange, WSJT-X also uses this grid code for an acknowledgement.
            if (grid == "RR73" && fields.types[0] == FTX_FIELD_CALL) stationField(station.report, grid);
            else stationField(station.grid, grid);
        }
        else if (fields.types[2] == FTX_FIELD_RST) stationField(station.report, token(extra));
    }
}

} // namespace ats
