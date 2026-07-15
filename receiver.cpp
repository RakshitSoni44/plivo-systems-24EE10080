#include <iostream>
#include <cstring>
#include <cstdint>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <thread>
#include <mutex>
#include <chrono>
#include <vector>
#include <cstdlib>

constexpr int RELAY_IN_PORT = 47002;
constexpr int RELAY_FB_PORT = 47003;
constexpr int HARNESS_OUT_PORT = 47020;
constexpr int PAYLOAD_SIZE = 160;
constexpr uint32_t RING_SIZE = 8192;

struct FrameSlot {
    uint32_t seq = 0xFFFFFFFF;
    uint8_t payload[PAYLOAD_SIZE] = {0};
};

std::vector<FrameSlot> ring(RING_SIZE);
std::vector<int64_t> last_nack_time(RING_SIZE, 0);
std::mutex mtx;

uint32_t expected_seq = 0;
uint32_t max_received = 0;
int64_t T0_ms = 0; 
int delay_ms = 40;

int sock_out;
sockaddr_in addr_out{};

int sock_fb;
sockaddr_in addr_fb{};

// Syncs perfectly with Python's time.time()
int64_t current_time_ms() {
    auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

// Thread 1: Paces packets perfectly to the harness deadlines
void playout_thread() {
    uint8_t out_buf[sizeof(uint32_t) + PAYLOAD_SIZE];

    while (true) {
        std::unique_lock<std::mutex> lock(mtx);
        uint32_t idx = expected_seq % RING_SIZE;

        if (ring[idx].seq == expected_seq) {
            // Frame is ready! Send immediately.
            uint32_t seq_net = htonl(expected_seq);
            std::memcpy(out_buf, &seq_net, sizeof(uint32_t));
            std::memcpy(out_buf + sizeof(uint32_t), ring[idx].payload, PAYLOAD_SIZE);

            sendto(sock_out, out_buf, sizeof(out_buf), 0, reinterpret_cast<sockaddr*>(&addr_out), sizeof(addr_out));

            expected_seq++;
            lock.unlock();
            continue; 
        }
        
        // Not ready. Wait up until the absolute harness deadline.
        int64_t now = current_time_ms();
        int64_t deadline = T0_ms + (expected_seq * 20) + delay_ms;

        if (now >= deadline - 1) { // 1ms grace period to ensure we don't play late
            expected_seq++; 
            lock.unlock();
            continue; 
        }
        
        lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// Thread 2: Aggressively asks for dropped packets
void nack_thread() {
    while (true) {
        // Reduced to 2ms so we notice missing packets almost instantly
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::lock_guard<std::mutex> lock(mtx);
        
        if (T0_ms == 0) continue; 
        
        int64_t now = current_time_ms();
        int64_t elapsed = now - T0_ms;
        
        uint32_t target_max = max_received;
        
        // TAIL DROP FIX: Give the network 50ms to deliver the packet naturally 
        // through Profile B's heavy jitter before we assume it was dropped.
        if (elapsed > 50) {
            uint32_t time_expected = (elapsed - 50) / 20;
            if (time_expected > target_max) {
                target_max = time_expected;
            }
        }

        // Cap the lookahead to prevent runaway loops if clock is skewed
        if (target_max > expected_seq + 100) {
            target_max = expected_seq + 100;
        }
        
        // Scan for missing gaps and NACK them. 
        for (uint32_t i = expected_seq; i <= target_max; i++) {
            uint32_t idx = i % RING_SIZE;
            if (ring[idx].seq != i) {
                // Cooldown set to 50ms. Guarantees we stay under the 2.0x limit and avoid network congestion.
                if (now - last_nack_time[idx] > 50) { 
                    uint32_t missing_seq_net = htonl(i);
                    sendto(sock_fb, &missing_seq_net, sizeof(missing_seq_net), 0, reinterpret_cast<sockaddr*>(&addr_fb), sizeof(addr_fb));
                    last_nack_time[idx] = now;
                }
            }
        }
    }
}

int main() {
    if (const char* env_delay = std::getenv("DELAY_MS")) {
        delay_ms = std::atoi(env_delay);
    }
    if (const char* env_t0 = std::getenv("T0")) {
        // Harness gives us absolute T0. We use it to perfectly sync our deadlines.
        double t0_float = std::atof(env_t0);
        T0_ms = static_cast<int64_t>(t0_float * 1000.0);
    }

    int sock_in = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in addr_in{};
    addr_in.sin_family = AF_INET;
    addr_in.sin_port = htons(RELAY_IN_PORT);
    addr_in.sin_addr.s_addr = inet_addr("127.0.0.1");
    bind(sock_in, reinterpret_cast<sockaddr*>(&addr_in), sizeof(addr_in));

    sock_out = socket(AF_INET, SOCK_DGRAM, 0);
    addr_out.sin_family = AF_INET;
    addr_out.sin_port = htons(HARNESS_OUT_PORT);
    addr_out.sin_addr.s_addr = inet_addr("127.0.0.1");
    
    sock_fb = socket(AF_INET, SOCK_DGRAM, 0);
    addr_fb.sin_family = AF_INET;
    addr_fb.sin_port = htons(RELAY_FB_PORT);
    addr_fb.sin_addr.s_addr = inet_addr("127.0.0.1");

    std::cout << "[Receiver] Started ARQ mode. Delay limit: " << delay_ms << " ms\n";

    std::thread p_thread(playout_thread);
    std::thread n_thread(nack_thread);

    uint8_t buf[2048];
    while (true) {
        ssize_t len = recv(sock_in, buf, sizeof(buf), 0);
        if (len < static_cast<ssize_t>(sizeof(uint32_t) + PAYLOAD_SIZE)) continue;

        uint32_t seq_net;
        std::memcpy(&seq_net, buf, sizeof(uint32_t));
        uint32_t seq = ntohl(seq_net);

        std::lock_guard<std::mutex> lock(mtx);
        
        if (seq >= expected_seq) {
            uint32_t idx = seq % RING_SIZE;
            ring[idx].seq = seq;
            std::memcpy(ring[idx].payload, buf + sizeof(uint32_t), PAYLOAD_SIZE);
            
            if (seq > max_received) {
                max_received = seq;
            }
        }
    }

    close(sock_in);
    p_thread.join();
    n_thread.join();
    return 0;
}