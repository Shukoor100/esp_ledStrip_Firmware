import socket
import threading
import tkinter as tk
from tkinter import scrolledtext, messagebox
from datetime import datetime


class EspTcpClientApp:
    def __init__(self, root: tk.Tk):
        self.root = root
        self.root.title("ESP32 TCP Byte Tester")
        self.root.geometry("620x480")

        self.sock: socket.socket | None = None
        self.connected = False

        # --- Connection Bar ---
        conn_frame = tk.Frame(root, padx=10, pady=8)
        conn_frame.pack(fill=tk.X)

        tk.Label(conn_frame, text="ESP32 IP:").pack(side=tk.LEFT)
        self.ip_entry = tk.Entry(conn_frame, width=16)
        self.ip_entry.insert(0, "192.168.4.1")  # Default ESP32 Soft-AP IP
        self.ip_entry.pack(side=tk.LEFT, padx=(4, 12))

        tk.Label(conn_frame, text="Port:").pack(side=tk.LEFT)
        self.port_entry = tk.Entry(conn_frame, width=7)
        self.port_entry.insert(0, "5000")
        self.port_entry.pack(side=tk.LEFT, padx=(4, 12))

        self.connect_btn = tk.Button(
            conn_frame, text="Connect", width=12, command=self.toggle_connection
        )
        self.connect_btn.pack(side=tk.LEFT)

        # --- Quick Test Buttons (Matches bytes.cpp examples) ---
        quick_frame = tk.Frame(root, padx=10, pady=2)
        quick_frame.pack(fill=tk.X)

        tk.Label(quick_frame, text="Quick Send:").pack(side=tk.LEFT)
        tk.Button(
            quick_frame,
            text="PING (0x01)",
            command=lambda: self.send_raw(b"\x01"),
        ).pack(side=tk.LEFT, padx=4)
        tk.Button(
            quick_frame,
            text="INFO (ASCII)",
            command=lambda: self.send_raw(b"INFO"),
        ).pack(side=tk.LEFT, padx=4)

        # --- Log Output ---
        log_frame = tk.Frame(root, padx=10, pady=6)
        log_frame.pack(fill=tk.BOTH, expand=True)

        self.log_area = scrolledtext.ScrolledText(
            log_frame, state=tk.DISABLED, font=("Consolas", 10)
        )
        self.log_area.pack(fill=tk.BOTH, expand=True)

        # --- Send Bar ---
        send_frame = tk.Frame(root, padx=10, pady=8)
        send_frame.pack(fill=tk.X)

        self.mode_var = tk.StringVar(value="HEX")
        tk.Radiobutton(
            send_frame, text="Hex", variable=self.mode_var, value="HEX"
        ).pack(side=tk.LEFT)
        tk.Radiobutton(
            send_frame, text="ASCII", variable=self.mode_var, value="ASCII"
        ).pack(side=tk.LEFT, padx=(0, 8))

        self.msg_entry = tk.Entry(send_frame, font=("Consolas", 10))
        self.msg_entry.insert(0, "01 02 03 FF")
        self.msg_entry.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=(0, 8))
        self.msg_entry.bind("<Return>", lambda _: self.on_send_click())

        self.send_btn = tk.Button(
            send_frame, text="Send", width=10, command=self.on_send_click
        )
        self.send_btn.pack(side=tk.LEFT)

        tk.Button(send_frame, text="Clear", command=self.clear_log).pack(
            side=tk.LEFT, padx=(6, 0)
        )

    def log(self, text: str):
        timestamp = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        self.log_area.config(state=tk.NORMAL)
        self.log_area.insert(tk.END, f"[{timestamp}] {text}\n")
        self.log_area.see(tk.END)
        self.log_area.config(state=tk.DISABLED)

    def clear_log(self):
        self.log_area.config(state=tk.NORMAL)
        self.log_area.delete("1.0", tk.END)
        self.log_area.config(state=tk.DISABLED)

    def toggle_connection(self):
        if self.connected:
            self.disconnect()
        else:
            self.connect()

    def connect(self):
        ip = self.ip_entry.get().strip()
        try:
            port = int(self.port_entry.get().strip())
        except ValueError:
            messagebox.showerror("Invalid Port", "Port must be a number.")
            return

        try:
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            self.sock.settimeout(3.0)
            self.sock.connect((ip, port))
            self.sock.settimeout(None)
            self.connected = True
            self.connect_btn.config(text="Disconnect")
            self.log(f"Connected to {ip}:{port}")

            threading.Thread(target=self.receive_loop, daemon=True).start()
        except Exception as e:
            self.sock = None
            self.log(f"Connection failed: {e}")

    def disconnect(self):
        self.connected = False
        if self.sock:
            try:
                self.sock.shutdown(socket.SHUT_RDWR)
                self.sock.close()
            except OSError:
                pass
            self.sock = None
        self.connect_btn.config(text="Connect")
        self.log("Disconnected")

    def receive_loop(self):
        while self.connected and self.sock:
            try:
                data = self.sock.recv(1024)
                if not data:
                    self.root.after(0, lambda: self.log("Server closed connection"))
                    self.root.after(0, self.disconnect)
                    break

                hex_str = " ".join(f"{b:02X}" for b in data)
                ascii_str = data.decode("utf-8", errors="replace").rstrip("\r\n")
                self.root.after(
                    0,
                    lambda h=hex_str, a=ascii_str: self.log(
                        f"RX ({len(data)}B) | HEX: {h} | ASCII: {a}"
                    ),
                )
            except OSError:
                break

    def send_raw(self, payload: bytes):
        if not self.connected or not self.sock:
            self.log("Not connected.")
            return

        try:
            self.sock.sendall(payload)
            hex_str = " ".join(f"{b:02X}" for b in payload)
            self.log(f"TX ({len(payload)}B) | HEX: {hex_str}")
        except Exception as e:
            self.log(f"Send error: {e}")
            self.disconnect()

    def on_send_click(self):
        raw_text = self.msg_entry.get().strip()
        if not raw_text:
            return

        if self.mode_var.get() == "HEX":
            try:
                # Accepts formats like "01 0A FF", "010AFF", or "0x01 0x0A"
                cleaned = raw_text.replace("0x", "").replace("0X", "")
                payload = bytes.fromhex(cleaned)
            except ValueError:
                messagebox.showerror(
                    "Invalid Hex",
                    "Enter valid hex bytes (e.g. '01 02 0A FF').",
                )
                return
        else:
            payload = raw_text.encode("utf-8")

        self.send_raw(payload)


if __name__ == "__main__":
    root = tk.Tk()
    app = EspTcpClientApp(root)
    root.mainloop()
