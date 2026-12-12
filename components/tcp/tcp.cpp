#include "tcp.hpp"
#include <cstring>
#include <cerrno>
#include "esp_log.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"

static const char *TAG = "TcpServer";

TcpServer::TcpServer(const Config &config) : config_(config) {}

TcpServer::~TcpServer() {
    stop();
}

void TcpServer::setReceiveCallback(ReceiveCallback cb) {
    on_receive_ = std::move(cb);
}

esp_err_t TcpServer::start() {
    if (running_) {
        return ESP_ERR_INVALID_STATE;
    }

    running_ = true;
    char task_name[24];
    snprintf(task_name, sizeof(task_name), "tcp_srv_%u", config_.port);

    BaseType_t res = xTaskCreate(
        &TcpServer::serverTask,
        task_name,
        config_.task_stack_size,
        this,
        config_.task_priority,
        &task_handle_
    );

    if (res != pdPASS) {
        running_ = false;
        ESP_LOGE(TAG, "Failed to create server task on port %u", config_.port);
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

void TcpServer::stop() {
    running_ = false;
    if (listen_sock_ >= 0) {
        shutdown(listen_sock_, SHUT_RDWR);
        close(listen_sock_);
        listen_sock_ = -1;
    }
}

int TcpServer::sendToClient(int client_sock, const void *data, size_t len) {
    if (client_sock < 0 || !data || len == 0) {
        return -1;
    }
    return send(client_sock, data, len, 0);
}

void TcpServer::serverTask(void *arg) {
    auto *self = static_cast<TcpServer *>(arg);
    self->run();
    self->task_handle_ = nullptr;
    vTaskDelete(nullptr);
}

void TcpServer::run() {
    struct sockaddr_in dest_addr = {};
    dest_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(config_.port);

    listen_sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (listen_sock_ < 0) {
        ESP_LOGE(TAG, "Unable to create socket: errno %d", errno);
        running_ = false;
        return;
    }

    int opt = 1;
    setsockopt(listen_sock_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    if (bind(listen_sock_, reinterpret_cast<struct sockaddr *>(&dest_addr), sizeof(dest_addr)) != 0) {
        ESP_LOGE(TAG, "Socket unable to bind on port %u: errno %d", config_.port, errno);
        close(listen_sock_);
        listen_sock_ = -1;
        running_ = false;
        return;
    }

    if (listen(listen_sock_, config_.backlog) != 0) {
        ESP_LOGE(TAG, "Error occurred during listen: errno %d", errno);
        close(listen_sock_);
        listen_sock_ = -1;
        running_ = false;
        return;
    }

    ESP_LOGI(TAG, "Listening on port %u", config_.port);

    uint8_t *rx_buffer = new uint8_t[config_.rx_buffer_size];

    while (running_) {
        struct sockaddr_storage source_addr;
        socklen_t addr_len = sizeof(source_addr);
        int client_sock = accept(listen_sock_, reinterpret_cast<struct sockaddr *>(&source_addr), &addr_len);

        if (client_sock < 0) {
            if (running_) {
                ESP_LOGE(TAG, "Unable to accept connection: errno %d", errno);
            }
            break;
        }

        if (config_.keep_alive) {
            int keep_alive = 1;
            setsockopt(client_sock, SOL_SOCKET, SO_KEEPALIVE, &keep_alive, sizeof(int));
            setsockopt(client_sock, IPPROTO_TCP, TCP_KEEPIDLE, &config_.keep_idle, sizeof(int));
            setsockopt(client_sock, IPPROTO_TCP, TCP_KEEPINTVL, &config_.keep_interval, sizeof(int));
            setsockopt(client_sock, IPPROTO_TCP, TCP_KEEPCNT, &config_.keep_count, sizeof(int));
        }

        ESP_LOGI(TAG, "Client connected on port %u (sock=%d)", config_.port, client_sock);

        while (running_) {
            int len = recv(client_sock, rx_buffer, config_.rx_buffer_size - 1, 0);
            if (len < 0) {
                ESP_LOGE(TAG, "recv failed: errno %d", errno);
                break;
            } else if (len == 0) {
                ESP_LOGI(TAG, "Client disconnected (port %u)", config_.port);
                break;
            } else {
                rx_buffer[len] = 0; // Null-terminate for convenience if handling strings
                if (on_receive_) {
                    on_receive_(client_sock, rx_buffer, static_cast<size_t>(len));
                }
            }
        }

        shutdown(client_sock, 0);
        close(client_sock);
    }

    delete[] rx_buffer;
    if (listen_sock_ >= 0) {
        close(listen_sock_);
        listen_sock_ = -1;
    }
    ESP_LOGI(TAG, "Server on port %u stopped", config_.port);
}
