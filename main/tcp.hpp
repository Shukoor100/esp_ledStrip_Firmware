#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

class TcpServer {
public:
    // Callback triggered when data arrives: (client_socket, data_ptr, length)
    using ReceiveCallback = std::function<void(int client_sock, const uint8_t *data, size_t len)>;

    struct Config {
        uint16_t port = 3333;
        size_t rx_buffer_size = 512;
        uint32_t task_stack_size = 4096;
        UBaseType_t task_priority = 5;
        int backlog = 2;              // Max pending connections in queue
        bool keep_alive = true;       // Enable TCP keep-alive
        int keep_idle = 5;            // Seconds idle before sending keepalive probes
        int keep_interval = 5;        // Seconds between keepalive probes
        int keep_count = 3;           // Failed probes before dropping connection
    };

    explicit TcpServer(const Config &config);
    ~TcpServer();

    // Prevent copying (each object owns a socket and FreeRTOS task)
    TcpServer(const TcpServer &) = delete;
    TcpServer &operator=(const TcpServer &) = delete;

    // Register data callback
    void setReceiveCallback(ReceiveCallback cb);

    // Start and stop the server task
    esp_err_t start();
    void stop();

    // Send data back to a connected client
    int sendToClient(int client_sock, const void *data, size_t len);

private:
    static void serverTask(void *arg);
    void run();

    Config config_;
    ReceiveCallback on_receive_;
    TaskHandle_t task_handle_ = nullptr;
    int listen_sock_ = -1;
    volatile bool running_ = false;
};
