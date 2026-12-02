// agent.hpp — agente de IA com function calling (API da Anthropic via libcurl).
// A LLM só devolve parâmetros da ferramenta set_ac; quem valida e grava é o
// apply_command() (state.hpp).
#pragma once
#include <curl/curl.h>

#include <stdexcept>
#include <string>

#include "state.hpp"

// Definição da ferramenta (JSON Schema). O servidor valida de novo em apply_command().
static const char* kToolsJson = R"json([
  {
    "name": "set_ac",
    "description": "Altera liga/desliga, modo e/ou temperatura de UM ar condicionado. Informe apenas o que o usuário pediu.",
    "input_schema": {
      "type": "object",
      "properties": {
        "device_id":  {"type": "string", "description": "id do aparelho, ex.: ac_sala_101"},
        "power":      {"type": "string", "enum": ["on", "off"]},
        "mode":       {"type": "string", "enum": ["cool", "heat", "dry", "fan", "auto"]},
        "setpoint_c": {"type": "integer", "minimum": 16, "maximum": 30}
      },
      "required": ["device_id"]
    }
  }
])json";

inline size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    static_cast<std::string*>(userdata)->append(ptr, size * nmemb);
    return size * nmemb;
}

inline json call_anthropic(const json& body, const std::string& api_key) {
    CURL* curl = curl_easy_init();
    if (!curl) throw std::runtime_error("curl_easy_init falhou");

    std::string response;
    const std::string payload = body.dump();

    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, ("x-api-key: " + api_key).c_str());
    headers = curl_slist_append(headers, "anthropic-version: 2023-06-01");
    headers = curl_slist_append(headers, "content-type: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, "https://api.anthropic.com/v1/messages");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);

    const CURLcode rc = curl_easy_perform(curl);
    long http = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK)
        throw std::runtime_error(std::string("falha de rede: ") + curl_easy_strerror(rc));
    if (http != 200)
        throw std::runtime_error("API retornou HTTP " + std::to_string(http) + ": " + response);
    return json::parse(response);
}

class Agent {
public:
    Agent(std::string state_path, std::string api_key)
        : state_path_(std::move(state_path)),
          api_key_(std::move(api_key)),
          tools_(json::parse(kToolsJson)) {}

    // Uma rodada de conversa. O histórico é mantido (permite perguntas de esclarecimento).
    std::string say(const std::string& user_text) {
        const size_t mark = messages_.size();
        try {
            json user = {{"role", "user"}, {"content", user_text}};
            messages_.push_back(user);

            for (int step = 0; step < 6; ++step) {
                json body = {{"model", "claude-sonnet-5-5"},
                             {"max_tokens", 1000},
                             {"system", system_prompt()},
                             {"tools", tools_},
                             {"messages", messages_}};
                json resp = call_anthropic(body, api_key_);

                json assistant = {{"role", "assistant"}, {"content", resp.at("content")}};
                messages_.push_back(assistant);

                if (resp.value("stop_reason", "") != "tool_use")
                    return collect_text(resp.at("content"));

                // executa cada chamada de ferramenta e devolve o resultado à LLM
                json results = json::array();
                for (const auto& block : resp.at("content")) {
                    if (block.value("type", "") != "tool_use") continue;

                    const json& input = block.at("input");
                    const std::string err = apply_command(state_path_, input);

                    std::string out;
                    if (!err.empty()) {
                        out = "ERRO: " + err;
                    } else {
                        const bool ok = wait_reported(
                            state_path_, input.at("device_id").get<std::string>(), 10);
                        out = ok ? "aplicado e confirmado pelo gateway"
                                 : "gravado, mas o gateway ainda não confirmou";
                    }
                    json r = {{"type", "tool_result"},
                              {"tool_use_id", block.at("id")},
                              {"content", out},
                              {"is_error", !err.empty()}};
                    results.push_back(r);
                }
                json tool_msg = {{"role", "user"}, {"content", results}};
                messages_.push_back(tool_msg);
            }
            return "(limite de passos atingido)";
        } catch (...) {
            // não deixa o histórico num estado inválido (ex.: tool_use sem tool_result)
            messages_.erase(messages_.begin() + mark, messages_.end());
            throw;
        }
    }

private:
    std::string system_prompt() const {
        return "Você controla ar-condicionados de várias marcas. Para qualquer pedido de "
               "ligar/desligar, mudar modo ou temperatura, use SEMPRE a ferramenta set_ac. "
               "Use apenas os ids abaixo (e seus apelidos); nunca invente aparelhos. "
               "Se o pedido for ambíguo (ex.: 'liga o ar' havendo vários aparelhos), pergunte qual. "
               "Em pedidos em lote (ex.: 'desliga todos'), peça confirmação antes de agir. "
               "Responda em português, de forma curta. Aparelhos: " +
               list_devices(state_path_).dump();
    }

    static std::string collect_text(const json& content) {
        std::string out;
        for (const auto& b : content)
            if (b.value("type", "") == "text") out += b.value("text", "");
        return out;
    }

    std::string state_path_;
    std::string api_key_;
    json tools_;
    json messages_ = json::array();
};
