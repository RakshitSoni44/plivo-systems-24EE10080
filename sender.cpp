#include <iostream>
#include <cstring>
#include <cstdint>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <thread>
#include <mutex>
#include <vector>

constexpr int HARNESS_IN_PORT = 47010;
constexpr int RELAY_OUT_PORT = 47001;
constexpr int RELAY_FB_PORT = 47004;
constexpr int PAYLOAD_SIZE = 160;
constexpr uint32_t RING_SIZE = 8192;

struct SenderSlot {
    uint32_t seq = 0xFFFFFFFF; // Init to invalid
    uint8_t payload[PAYLOAD_SIZE] = {0};
};

std::vector<SenderSlot> sender_ring(RING_SIZE);
std::mutex sender_mtx;
int sock_out;
sockaddr_in addr_out{};

// Thread to listen for Negative Acknowledgements (NACKs) from the receiver
void feedback_thread() {
    int sock_fb = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in addr_fb{};
    addr_fb.sin_family = AF_INET;
    addr_fb.sin_port = htons(RELAY_FB_PORT);
    addr_fb.sin_addr.s_addr = inet_addr("127.0.0.1");
    bind(sock_fb, reinterpret_cast<sockaddr*>(&addr_fb), sizeof(addr_fb));

    uint32_t missing_seq_net;
    while (true) {
        // Wait for a 4-byte NACK
        ssize_t len = recv(sock_fb, &missing_seq_net, sizeof(missing_seq_net), 0);
        if (len == sizeof(uint32_t)) {
            uint32_t missing_seq = ntohl(missing_seq_net);
            
            std::lock_guard<std::mutex> lock(sender_mtx);
            uint32_t idx = missing_seq % RING_SIZE;
            
            // If we still have the dropped packet in our history, resend it immediately!
            if (sender_ring[idx].seq == missing_seq) {
                uint8_t out_buf[sizeof(uint32_t) + PAYLOAD_SIZE];
                std::memcpy(out_buf, &missing_seq_net, sizeof(uint32_t));
                std::memcpy(out_buf + sizeof(uint32_t), sender_ring[idx].payload, PAYLOAD_SIZE);
                sendto(sock_out, out_buf, sizeof(out_buf), 0, reinterpret_cast<sockaddr*>(&addr_out), sizeof(addr_out));
            }
        }
    }
}

int main() {
    int sock_in;
    sockaddr_in addr_in{};
    uint8_t buf[2048];

    // 1. Setup socket for receiving from harness
    sock_in = socket(AF_INET, SOCK_DGRAM, 0);
    addr_in.sin_family = AF_INET;
    addr_in.sin_port = htons(HARNESS_IN_PORT);
    addr_in.sin_addr.s_addr = inet_addr("127.0.0.1");
    bind(sock_in, reinterpret_cast<sockaddr*>(&addr_in), sizeof(addr_in));

    // 2. Setup socket for sending to relay
    sock_out = socket(AF_INET, SOCK_DGRAM, 0);
    addr_out.sin_family = AF_INET;
    addr_out.sin_port = htons(RELAY_OUT_PORT);
    addr_out.sin_addr.s_addr = inet_addr("127.0.0.1");

    std::cout << "[Sender] Started in ARQ Mode.\n";

    // Start feedback listener
    std::thread fb_thread(feedback_thread);

    while (true) {
        ssize_t len = recv(sock_in, buf, sizeof(buf), 0);
        if (len < static_cast<ssize_t>(sizeof(uint32_t) + PAYLOAD_SIZE)) continue;

        uint32_t seq_net;
        std::memcpy(&seq_net, buf, sizeof(uint32_t));
        uint32_t seq = ntohl(seq_net);
        
        // Save to history ring buffer for potential NACKs
        {
            std::lock_guard<std::mutex> lock(sender_mtx);
            uint32_t idx = seq % RING_SIZE;
            sender_ring[idx].seq = seq;
            std::memcpy(sender_ring[idx].payload, buf + sizeof(uint32_t), PAYLOAD_SIZE);
        }

        // Send normal packet (Exactly 164 bytes to stay well under 2.0x limit)
        sendto(sock_out, buf, len, 0, reinterpret_cast<sockaddr*>(&addr_out), sizeof(addr_out));
    }

    close(sock_in);
    close(sock_out);
    fb_thread.join();
    return 0;
}