#include "script_server.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "script_srv";

static constexpr size_t MAX_FILE_SIZE = 16 * 1024;  // per script
static constexpr size_t MAX_NAME_LEN  = 32;
static constexpr size_t CHUNK_SIZE    = 1024;
static const char *URI_PREFIX         = "/files";

static httpd_handle_t s_server = nullptr;
static std::string s_base;

// ---------- helpers ----------

// Allowed: letters, digits, '_', '-', '.', must end in ".lua", must not start with '.'.
// No '/' is allowed, so path traversal is impossible.
static bool valid_name(const std::string &n)
{
    if (n.empty() || n.size() > MAX_NAME_LEN) return false;
    if (n[0] == '.') return false;
    for (char c : n) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    static const char ext[] = ".lua";
    return n.size() > 4 && n.compare(n.size() - 4, 4, ext) == 0;
}

static std::string path_for(const std::string &name)
{
    return s_base + "/" + name;
}

// Sends an error. Pass close=true when the request body was not fully read,
// so the connection is dropped instead of being reused with leftover bytes.
static esp_err_t send_error(httpd_req_t *req, const char *status, const char *msg, bool close = false)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, msg);
    return close ? ESP_FAIL : ESP_OK;
}

enum class Target { Collection, File, Invalid };

static Target parse_target(httpd_req_t *req, std::string &name)
{
    const char *uri = req->uri;
    size_t plen = strlen(URI_PREFIX);
    if (strncmp(uri, URI_PREFIX, plen) != 0) return Target::Invalid;

    const char *p = uri + plen;
    std::string rest(p, strcspn(p, "?#"));   // strip query string

    if (rest.empty() || rest == "/") return Target::Collection;
    if (rest[0] != '/') return Target::Invalid;

    name = rest.substr(1);
    return valid_name(name) ? Target::File : Target::Invalid;
}

// ---------- operations ----------

static esp_err_t list_files(httpd_req_t *req)
{
    DIR *d = opendir(s_base.c_str());
    if (!d) return send_error(req, "500 Internal Server Error", "cannot open directory");

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");

    bool first = true;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_type == DT_DIR) continue;
        std::string name = e->d_name;
        if (!valid_name(name)) continue;   // hides *.tmp and foreign files

        struct stat st;
        if (stat(path_for(name).c_str(), &st) != 0) continue;

        char buf[128];
        snprintf(buf, sizeof(buf), "%s{\"name\":\"%s\",\"size\":%ld}",
                 first ? "" : ",", name.c_str(), (long)st.st_size);
        httpd_resp_sendstr_chunk(req, buf);
        first = false;
    }
    closedir(d);

    httpd_resp_sendstr_chunk(req, "]");
    return httpd_resp_sendstr_chunk(req, nullptr);
}

static esp_err_t read_file(httpd_req_t *req, const std::string &name)
{
    FILE *f = fopen(path_for(name).c_str(), "rb");
    if (!f) return send_error(req, "404 Not Found", "file not found");

    char *buf = (char *)malloc(CHUNK_SIZE);
    if (!buf) {
        fclose(f);
        return send_error(req, "500 Internal Server Error", "out of memory");
    }

    httpd_resp_set_type(req, "text/plain");
    esp_err_t err = ESP_OK;
    size_t n;
    while ((n = fread(buf, 1, CHUNK_SIZE, f)) > 0) {
        err = httpd_resp_send_chunk(req, buf, n);
        if (err != ESP_OK) break;
    }
    free(buf);
    fclose(f);

    if (err != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, nullptr, 0);
}

static esp_err_t upload_file(httpd_req_t *req, const std::string &name)
{
    size_t remaining = req->content_len;
    if (remaining > MAX_FILE_SIZE) {
        return send_error(req, "413 Payload Too Large", "script too large (max 16 KB)", true);
    }

    std::string path = path_for(name);
    std::string tmp  = path + ".tmp";

    struct stat st;
    bool existed = (stat(path.c_str(), &st) == 0);

    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return send_error(req, "500 Internal Server Error", "cannot create file", true);

    char *buf = (char *)malloc(CHUNK_SIZE);
    if (!buf) {
        fclose(f);
        unlink(tmp.c_str());
        return send_error(req, "500 Internal Server Error", "out of memory", true);
    }

    bool ok = true;
    const char *fail_status = "500 Internal Server Error";
    const char *fail_msg = "upload failed";
    int timeouts = 0;

    while (remaining > 0) {
        int r = httpd_req_recv(req, buf, remaining < CHUNK_SIZE ? remaining : CHUNK_SIZE);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 5) { ok = false; fail_msg = "receive timeout"; break; }
            continue;
        }
        if (r <= 0) { ok = false; fail_msg = "connection error"; break; }

        if (fwrite(buf, 1, r, f) != (size_t)r) {
            ok = false;
            fail_status = "507 Insufficient Storage";
            fail_msg = "filesystem full";
            break;
        }
        remaining -= r;
    }
    free(buf);

    if (fclose(f) != 0 && ok) {
        ok = false;
        fail_status = "507 Insufficient Storage";
        fail_msg = "write failed";
    }

    if (!ok) {
        unlink(tmp.c_str());
        return send_error(req, fail_status, fail_msg, true);
    }

    // Replace the old file only after the new one is completely written.
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(path.c_str());
        if (rename(tmp.c_str(), path.c_str()) != 0) {
            unlink(tmp.c_str());
            return send_error(req, "500 Internal Server Error", "rename failed");
        }
    }

    ESP_LOGI(TAG, "%s %s (%u bytes)", existed ? "updated" : "created",
             name.c_str(), (unsigned)req->content_len);

    char resp[128];
    snprintf(resp, sizeof(resp), "{\"name\":\"%s\",\"size\":%u}",
             name.c_str(), (unsigned)req->content_len);
    httpd_resp_set_status(req, existed ? "200 OK" : "201 Created");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t delete_file(httpd_req_t *req, const std::string &name)
{
    std::string path = path_for(name);
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return send_error(req, "404 Not Found", "file not found");
    if (unlink(path.c_str()) != 0)    return send_error(req, "500 Internal Server Error", "delete failed");

    ESP_LOGI(TAG, "deleted %s", name.c_str());
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"deleted\":true}");
}

// ---------- HTTP handlers ----------

static esp_err_t handle_get(httpd_req_t *req)
{
    std::string name;
    switch (parse_target(req, name)) {
        case Target::Collection: return list_files(req);
        case Target::File:       return read_file(req, name);
        default: return send_error(req, "400 Bad Request", "invalid file name (use letters, digits, _ - . and end with .lua)");
    }
}

static esp_err_t handle_put(httpd_req_t *req)
{
    std::string name;
    if (parse_target(req, name) != Target::File) {
        return send_error(req, "400 Bad Request", "use /files/<name>.lua", true);
    }
    return upload_file(req, name);
}

static esp_err_t handle_delete(httpd_req_t *req)
{
    std::string name;
    if (parse_target(req, name) != Target::File) {
        return send_error(req, "400 Bad Request", "use /files/<name>.lua");
    }
    return delete_file(req, name);
}

// ---------- public API ----------

esp_err_t script_server_start(const char *base_path, uint16_t port)
{
    if (s_server) return ESP_OK;
    s_base = base_path;

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port      = port;
    cfg.stack_size       = 6144;
    cfg.max_uri_handlers = 16;
    cfg.uri_match_fn     = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 10;

    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        s_server = nullptr;
        return err;
    }

    struct Route { httpd_method_t method; esp_err_t (*handler)(httpd_req_t *); };
    const Route routes[] = {
        { HTTP_GET,    handle_get    },
        { HTTP_PUT,    handle_put    },
        { HTTP_POST,   handle_put    },
        { HTTP_DELETE, handle_delete },
    };

    for (const Route &r : routes) {
        httpd_uri_t u = {};
        u.uri      = "/files*";      // matches /files and /files/<anything>
        u.method   = r.method;
        u.handler  = r.handler;
        u.user_ctx = nullptr;
        err = httpd_register_uri_handler(s_server, &u);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register handler failed: %s", esp_err_to_name(err));
            httpd_stop(s_server);
            s_server = nullptr;
            return err;
        }
    }

    ESP_LOGI(TAG, "script server on port %u, dir %s", port, base_path);
    return ESP_OK;
}

httpd_handle_t script_server_handle()
{
    return s_server;
}

esp_err_t script_server_stop()
{
    if (!s_server) return ESP_OK;
    esp_err_t err = httpd_stop(s_server);
    s_server = nullptr;
    return err;
}