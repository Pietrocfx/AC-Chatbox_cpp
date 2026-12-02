// state.hpp — modelo de dados (state.json), validação e aplicação de comandos.
// A IA nunca escreve no arquivo diretamente: ela só consegue chamar
// apply_command(), que valida tudo antes de gravar.
#pragma once
#include <chrono>
#include <ctime>
#include <functional>
#include <iomanip>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "file_store.hpp"

using json = nlohmann::json;

constexpr int  kMinSetpointC      = 16;   // faixa permitida de temperatura
constexpr int  kMaxSetpointC      = 30;
constexpr long kMinPowerIntervalS = 180;  // tempo mínimo entre liga/desliga (compressor)

inline long now_epoch() {
    using namespace std::chrono;
    return static_cast<long>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

inline std::string now_iso() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S%z");
    return os.str();
}

inline std::string new_command_id() {
    static std::mt19937_64 rng{std::random_device{}()};
    std::ostringstream os;
    os << std::hex << (rng() & 0xFFFFFF);
    return os.str();
}

// Leitura não precisa de lock: a escrita é atômica (rename).
inline json load_state(const std::string& path) {
    return json::parse(read_file(path));
}

// lock → lê → mutate(state) → grava (só se mutate devolver true).
inline void update_state(const std::string& path,
                         const std::function<bool(json&)>& mutate) {
    update_file(path, [&](std::string& text) {
        json state = json::parse(text);
        if (!mutate(state)) return false;
        state["updated_at"] = now_iso();
        text = state.dump(2);
        return true;
    });
}

// Valida e aplica um comando em "desired".
// Devolve "" se deu certo; caso contrário, a mensagem de erro (que volta para a LLM).
inline std::string apply_command(const std::string& path, const json& cmd) {
    static const std::set<std::string> kModes = {"cool", "heat", "dry", "fan", "auto"};
    std::string error;

    try {
        update_state(path, [&](json& state) {
            // 1) aparelho existe?
            if (!cmd.contains("device_id") || !cmd.at("device_id").is_string()) {
                error = "device_id ausente";
                return false;
            }
            const std::string id = cmd.at("device_id").get<std::string>();

            json* dev = nullptr;
            for (auto& d : state["devices"]) {
                if (d.value("id", "") == id) { dev = &d; break; }
            }
            if (!dev) {
                error = "aparelho '" + id + "' não existe";
                return false;
            }

            json& desired = (*dev)["desired"];
            if (!desired.is_object()) desired = json::object();
            json& meta = (*dev)["meta"];
            if (!meta.is_object()) meta = json::object();

            // 2) valida os campos pedidos, numa cópia (só grava se tudo for válido)
            json novo = desired;
            bool pediu = false;

            if (cmd.contains("power")) {
                const std::string p = cmd.at("power").is_string()
                                          ? cmd.at("power").get<std::string>() : "";
                if (p != "on" && p != "off") {
                    error = "power deve ser 'on' ou 'off'";
                    return false;
                }
                novo["power"] = p;
                pediu = true;
            }
            if (cmd.contains("mode")) {
                const std::string m = cmd.at("mode").is_string()
                                          ? cmd.at("mode").get<std::string>() : "";
                if (!kModes.count(m)) {
                    error = "mode inválido (use cool, heat, dry, fan ou auto)";
                    return false;
                }
                novo["mode"] = m;
                pediu = true;
            }
            if (cmd.contains("setpoint_c")) {
                const json& t = cmd.at("setpoint_c");
                if (!t.is_number_integer() ||
                    t.get<int>() < kMinSetpointC || t.get<int>() > kMaxSetpointC) {
                    error = "setpoint_c deve ser inteiro entre " +
                            std::to_string(kMinSetpointC) + " e " +
                            std::to_string(kMaxSetpointC);
                    return false;
                }
                novo["setpoint_c"] = t.get<int>();
                pediu = true;
            }
            if (!pediu) {
                error = "nenhuma alteração pedida";
                return false;
            }

            // 3) proteção do compressor: intervalo mínimo entre liga/desliga
            if (novo.value("power", "") != desired.value("power", "")) {
                const long espera =
                    kMinPowerIntervalS - (now_epoch() - meta.value("power_changed_at", 0L));
                if (espera > 0) {
                    error = "aguarde " + std::to_string(espera) +
                            " s para ligar/desligar de novo (proteção do compressor)";
                    return false;
                }
                meta["power_changed_at"] = now_epoch();
            }

            // 4) grava
            desired = novo;
            meta["last_command_by"] = "chatbot";
            meta["command_id"] = new_command_id();
            return true;
        });
    } catch (const std::exception& e) {
        return std::string("erro interno: ") + e.what();
    }
    return error;
}

// Lista id + apelidos para colocar no prompt da LLM ("sala 101" → ac_sala_101).
inline json list_devices(const std::string& path) {
    json out = json::array();
    json state = load_state(path);
    for (const auto& d : state.at("devices")) {
        json item = {{"id", d.value("id", "")},
                     {"aliases", d.value("aliases", json::array())}};
        out.push_back(item);
    }
    return out;
}

// Espera o gateway copiar "desired" para "reported" (confirmação do comando).
inline bool wait_reported(const std::string& path, const std::string& id, int timeout_s) {
    auto igual = [](const json& a, const json& b, const char* k) {
        return a.contains(k) && b.contains(k) && a.at(k) == b.at(k);
    };
    for (int i = 0; i < timeout_s * 2; ++i) {
        try {
            json state = load_state(path);
            for (const auto& d : state.at("devices")) {
                if (d.value("id", "") != id) continue;
                const json& des = d.at("desired");
                const json& rep = d.at("reported");
                bool ok = true;
                for (const char* k : {"power", "mode", "setpoint_c"})
                    if (des.contains(k) && !igual(des, rep, k)) ok = false;
                if (ok) return true;
            }
        } catch (const std::exception&) { /* tenta de novo */ }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    return false;
}
