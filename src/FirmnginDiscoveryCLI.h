#pragma once
#include "FirmnginRadioGateway.h"

// Optional line-oriented console. Receive bytes and ESP-NOW frames on the loop
// task only. The menu never prints credentials or changes cloud assignments.
class FirmnginDiscoveryCLI {
    Firmngin &cloud;
    FirmnginRadioGateway &radio;
    std::map<FngText, uint32_t> nearby;
    std::vector<FngText> routes;
    bool scanning = true, overflow = false;
    char line[40] = {};
    size_t used = 0;
    uint32_t lastSync = 0;

    void prune() {
        for (auto it = nearby.begin(); it != nearby.end();) {
            if (fng_now_ms() - it->second >= 90000UL) it = nearby.erase(it);
            else ++it;
        }
    }
    void show(const FngText &id) {
        Console.printf("%s  %s\n", id.c_str(), radio.authenticated(id) ? "authenticated" :
                       cloud.child(id).isBound() ? "assigned, awaiting handshake" : "unverified sighting");
    }
    void execute() {
        FngText cmd = fng_trim(line);
        if (!cmd.length()) return;
        if (cmd == "scan" || cmd == "1") {
            scanning = true;
            Console.println("Listening for discovery frames. Use list to see recent IDs.");
        } else if (cmd == "list" || cmd == "2") {
            prune();
            Console.println("Radio sightings in the last 90 seconds");
            if (nearby.empty()) Console.println("(none)");
            for (const auto &entry : nearby) show(entry.first);
        } else if (cmd == "bound" || cmd == "3") {
            unsigned count = 0;
            for (const auto &id : routes) {
                if (!cloud.child(id).isBound()) continue;
                show(id);
                ++count;
            }
            if (!count) Console.println("No synchronized assignments. Check gateway connectivity.");
        } else if (cmd == "sync" || cmd == "4") {
            if (lastSync && fng_now_ms() - lastSync < 5000UL) Console.println("Try again in a few seconds.");
            else {
                lastSync = fng_now_ms();
                Console.println(cloud.syncGatewayRoutes() ? "Route refresh requested." : "Refresh unavailable.");
            }
        } else if (cmd == "stop" || cmd == "5") {
            scanning = false;
            Console.println("New discovery paused. Assigned children still work.");
        } else if (cmd == "clear" || cmd == "6") {
            nearby.clear();
            Console.println("Local sightings cleared. Assignments unchanged.");
        } else menu();
    }

public:
    FirmnginDiscoveryCLI(Firmngin &device, FirmnginRadioGateway &link) : cloud(device), radio(link) {}
    void menu() {
        Console.println("ESP-NOW discovery | 1 scan | 2 list | 3 bound | 4 sync | 5 stop | 6 clear | help");
        Console.println("Press the pairing buttons on both boards. A sighting is not proof of identity.");
    }
    void begin() {
        cloud.onGatewayRoutes([this](const std::vector<GatewayRoute> &snapshot) {
            routes.clear();
            for (const auto &route : snapshot) routes.push_back(route.localDeviceId);
        });
        menu();
    }
    void input(int c) {
        if (c == '\r' || c == '\n') {
            line[used] = 0;
            if (overflow) Console.println("Command too long.");
            else execute();
            used = 0;
            overflow = false;
        } else if (c == 8 || c == 127) {
            if (used) --used;
        } else if (c >= 32 && c <= 126) {
            if (used < sizeof(line) - 1) line[used++] = (char)c;
            else overflow = true;
        }
    }
    void receive(const char *frame) {
        if (!frame) return;
        bool joining = strncmp(frame, "+J ", 3) == 0;
        if (joining || strncmp(frame, "H ", 2) == 0) {
            char id[65], challenge[25], extra;
            if (sscanf(frame + (joining ? 3 : 2), "%64[A-Za-z0-9_.-] %24[0-9a-f]%c", id, challenge, &extra) != 2 ||
                strlen(challenge) != 24) return;
            if (!scanning && !cloud.child(id).isBound()) return;
            if (scanning) {
                prune();
                auto found = nearby.find(id);
                if (found != nearby.end()) found->second = fng_now_ms();
                else if (nearby.size() < 64) {
                    nearby.emplace(FngText(id), fng_now_ms());
                    show(id);
                }
            }
        }
        radio.receive(frame);
    }
};
