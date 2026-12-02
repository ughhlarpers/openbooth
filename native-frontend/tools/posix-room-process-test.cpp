#include "../Source/PosixRoomProcess.h"

#include <future>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace std::chrono_literals;
using syzygy::PosixRoomProcess;

static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void send(PosixRoomProcess& child, std::string_view packet) {
    while (!packet.empty()) {
        const auto count = child.writeSome(packet.data(), packet.size());
        require(count != 0, "room helper write failed");
        packet.remove_prefix(count);
    }
}

static std::string readLine(PosixRoomProcess& child) {
    auto reader = std::async(std::launch::async, [&] {
        std::string message;
        for (char byte; message.size() < 4096 && child.readSome(&byte, 1);) {
            if (byte == '\n') return message;
            message.push_back(byte);
        }
        throw std::runtime_error("room helper response ended before newline");
    });
    if (reader.wait_for(5s) != std::future_status::ready) {
        child.interrupt();
        throw std::runtime_error("timed out reading room helper response");
    }
    return reader.get();
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--hang") {
        if (::write(STDOUT_FILENO, "ready\n", 6) != 6) return 1;
        for (;;) ::pause();
    }
    if (argc != 3) return 2;

    try {
        PosixRoomProcess child;
        bool launchFailed = false;
        try {
            child.start(argv[1] + std::string("/unlaunchable"), argv[2]);
        } catch (const std::system_error&) {
            launchFailed = true;
        }
        require(launchFailed, "invalid executable unexpectedly launched");

        child.start(argv[1], argv[2]);
        const auto ready = readLine(child);
        require(ready.find("\"t\":\"ready\"") != std::string::npos &&
                ready.find("\"protocol\":21,") != std::string::npos, "wrong room helper handshake");
        send(child, "{\"t\":");
        send(child, "\"unknown\"}\n");
        require(readLine(child).find("Unknown room command") != std::string::npos,
                "room helper did not parse fragmented input");
        send(child, "{\"t\":\"quit\"}\n");
        require(child.waitForExit(5s), "room helper did not quit");
        require(child.writeSome("x", 1) == 0, "closed subprocess accepted a write");
        child.closeSocket();

        child.start(argv[1], argv[2]);
        readLine(child);
        child.closeSocket();
        require(child.waitForExit(5s), "room helper did not exit on parent socket close");

        child.start(argv[0], "--hang");
        require(readLine(child) == "ready", "hung helper fixture failed to start");
        auto pendingRead = std::async(std::launch::async, [&] {
            char byte;
            return child.readSome(&byte, 1);
        });
        auto pendingWrite = std::async(std::launch::async, [&] {
            std::string block(65536, 'x');
            while (child.writeSome(block.data(), block.size()) != 0) {}
        });
        const bool hung = !child.waitForExit(30ms);
        child.interrupt();
        const bool readerWoke = pendingRead.wait_for(1s) == std::future_status::ready;
        const bool writerWoke = pendingWrite.wait_for(1s) == std::future_status::ready;
        // Kill before checking results so failure cannot leave blocked futures.
        child.terminate();
        require(hung, "hung helper exited unexpectedly");
        require(readerWoke && writerWoke && pendingRead.get() == 0,
                "room helper I/O did not unblock on shutdown");
        pendingWrite.get();
        require(child.waitForExit(0ms), "hung helper was not reaped");
        std::cout << "POSIX room helper: launch failure, v21 handshake, fragmented input, quit, EOF and forced shutdown passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
