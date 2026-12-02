// gateway_sim.cpp — gateway simulado (substitui o ESP32/supervisório nos testes).
// A cada 2 s copia "desired" → "reported", como se o comando tivesse sido enviado
// ao aparelho. Uso: ./gateway_sim [caminho/do/state.json]
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

#include "state.hpp"

int main(int argc, char** argv) {
    const std::string path = argc > 1 ? argv[1] : "state.json";
    std::cout << "Gateway simulado lendo " << path << " (Ctrl+C para sair)\n";

    while (true) {
        try {
            update_state(path, [](json& state) {
                bool changed = false;
                for (auto& d : state["devices"]) {
                    json& des = d["desired"];
                    json& rep = d["reported"];
                    if (!rep.is_object()) { rep = json::object(); changed = true; }

                    for (const char* k : {"power", "mode", "setpoint_c", "fan"}) {
                        if (des.contains(k) && (!rep.contains(k) || rep[k] != des[k])) {
                            rep[k] = des[k];
                            changed = true;
                            std::cout << d.value("id", "?") << ": " << k << " = "
                                      << des[k].dump() << "\n";
                        }
                    }
                    if (!rep.value("online", false)) { rep["online"] = true; changed = true; }
                }
                return changed;
            });
        } catch (const std::exception& e) {
            std::cerr << "[gateway] " << e.what() << "\n";
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}
