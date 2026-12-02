// main.cpp — chat no terminal. Uso: ./chatbot [caminho/do/state.json]
// Requer a variável de ambiente ANTHROPIC_API_KEY.
#include <cstdlib>
#include <iostream>
#include <string>

#ifdef _WIN32
#  define NOMINMAX
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif

#include "agent.hpp"

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    const char* key = std::getenv("ANTHROPIC_API_KEY");
    if (!key) {
        std::cerr << "Defina a variável de ambiente ANTHROPIC_API_KEY.\n";
        return 1;
    }
    const std::string path = argc > 1 ? argv[1] : "state.json";

    curl_global_init(CURL_GLOBAL_DEFAULT);
    {
        Agent agent(path, key);
        std::cout << "Chatbot de ar-condicionados (digite 'sair' para encerrar)\n";

        std::string line;
        while (true) {
            std::cout << "> " << std::flush;
            if (!std::getline(std::cin, line) || line == "sair") break;
            if (line.empty()) continue;
            try {
                std::cout << agent.say(line) << "\n";
            } catch (const std::exception& e) {
                std::cerr << "[erro] " << e.what() << "\n";
            }
        }
    }
    curl_global_cleanup();
    return 0;
}
