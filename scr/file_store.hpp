// file_store.hpp — leitura, escrita atômica e lock entre processos.
// Sem dependências externas. Quem escrever no state.json (chatbot, gateway,
// supervisório) deve passar SEMPRE por update_file().
#pragma once
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#  define NOMINMAX
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/file.h>
#  include <unistd.h>
#endif

// Lock exclusivo entre processos, mantido enquanto o objeto existir (RAII).
// No Linux/macOS usa flock(); no Windows, LockFileEx().
class FileLock {
public:
    explicit FileLock(const std::string& path) {
#ifdef _WIN32
        h_ = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE)
            throw std::runtime_error("não foi possível abrir " + path);
        OVERLAPPED ov{};
        if (!LockFileEx(h_, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &ov)) {
            CloseHandle(h_);
            throw std::runtime_error("LockFileEx falhou");
        }
#else
        fd_ = ::open(path.c_str(), O_CREAT | O_RDWR, 0666);
        if (fd_ < 0) throw std::runtime_error("não foi possível abrir " + path);
        if (::flock(fd_, LOCK_EX) != 0) {
            ::close(fd_);
            throw std::runtime_error("flock falhou");
        }
#endif
    }

    ~FileLock() {
#ifdef _WIN32
        OVERLAPPED ov{};
        UnlockFileEx(h_, 0, 1, 0, &ov);
        CloseHandle(h_);
#else
        ::flock(fd_, LOCK_UN);
        ::close(fd_);
#endif
    }

    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

private:
#ifdef _WIN32
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

inline std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("não foi possível ler " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Grava num arquivo temporário e troca pelo definitivo de uma vez (rename).
// Quem só LÊ o arquivo vê sempre a versão antiga completa ou a nova completa.
inline void write_atomic(const std::string& path, const std::string& content) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("não foi possível criar " + tmp);
        out << content;
        out.flush();
        if (!out) throw std::runtime_error("falha ao escrever " + tmp);
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw std::runtime_error("não foi possível substituir " + path);
    }
#else
    std::filesystem::rename(tmp, path);
#endif
}

// Ciclo completo sob lock: lê → altera → grava (só se `mutate` devolver true).
inline void update_file(const std::string& path,
                        const std::function<bool(std::string&)>& mutate) {
    FileLock lock(path + ".lock");
    std::string text = read_file(path);
    if (mutate(text)) write_atomic(path, text);
}
