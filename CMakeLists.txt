cmake_minimum_required(VERSION 3.16)
project(ac_chatbot CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/utf-8)
endif()

find_package(Threads REQUIRED)
find_package(CURL REQUIRED)

# nlohmann/json: baixa na configuração. No Ubuntu/Debian também dá para usar
#   sudo apt install nlohmann-json3-dev libcurl4-openssl-dev
include(FetchContent)
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(json)

add_executable(chatbot main.cpp)
target_link_libraries(chatbot PRIVATE CURL::libcurl nlohmann_json::nlohmann_json Threads::Threads)

add_executable(gateway_sim gateway_sim.cpp)
target_link_libraries(gateway_sim PRIVATE nlohmann_json::nlohmann_json Threads::Threads)
