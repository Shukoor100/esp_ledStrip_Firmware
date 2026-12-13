import socket
import threading
import tkinter as tk
from tkinter import scrolledtext, messagebox, colorchooser
from datetime import datetime


# Protocol definitions
HEADER = bytes([0xAA, 0x55])
FOOTER = bytes([0x55, 0xAA])

CMD_SET_RGB = 0x01

PACKET_SIZE = 9


class EspTcpClientApp:

    def __init__(self, root: tk.Tk):

        self.root = root
        self.root.title("ESP32 TCP Client")
        self.root.geometry("720x680")

        self.sock = None
        self.connected = False

        # Automatic reconnection settings
        self.manual_disconnect = False
        self.reconnect_in_progress = False
        self.reconnect_delay = 2       # seconds between attempts
        self.reconnect_max_tries = 10
        self.server_ip = None
        self.server_port = None

        # Connection
        conn_frame = tk.Frame(root, padx=10, pady=8)
        conn_frame.pack(fill=tk.X)

        tk.Label(conn_frame, text="ESP32 IP:").pack(side=tk.LEFT)

        self.ip_entry = tk.Entry(conn_frame, width=16)
        self.ip_entry.insert(0, "192.168.4.1")
        self.ip_entry.pack(side=tk.LEFT, padx=5)

        tk.Label(conn_frame, text="Port:").pack(side=tk.LEFT)

        self.port_entry = tk.Entry(conn_frame, width=7)
        self.port_entry.insert(0, "5000")
        self.port_entry.pack(side=tk.LEFT, padx=5)

        self.connect_btn = tk.Button(
            conn_frame,
            text="Connect",
            width=12,
            command=self.toggle_connection
        )
        self.connect_btn.pack(side=tk.LEFT, padx=5)

        # RGB LED Setter
        led_frame = tk.LabelFrame(
            root,
            text="WS2812B LED Setter",
            padx=10,
            pady=10
        )
        led_frame.pack(fill=tk.X, padx=10, pady=5)

        # LED index
        tk.Label(led_frame, text="LED Index:").grid(
            row=0, column=0, sticky="w"
        )

        self.led_index = tk.Spinbox(
            led_frame,
            from_=0,
            to=255,
            width=7
        )
        self.led_index.grid(row=0, column=1, padx=5)

        # RGB entries and sliders
        self.rgb_entries = []
        self.rgb_vars = []

        for i, name in enumerate(("Red", "Green", "Blue")):

            tk.Label(
                led_frame,
                text=name
            ).grid(row=i + 1, column=0, sticky="w")

            var = tk.IntVar(value=0)
            self.rgb_vars.append(var)

            slider = tk.Scale(
                led_frame,
                from_=0,
                to=255,
                orient=tk.HORIZONTAL,
                variable=var,
                length=300,
                command=lambda value: self.update_color_preview()
            )
            slider.grid(row=i + 1, column=1, sticky="ew", padx=5)

            entry = tk.Entry(led_frame, width=6)
            entry.insert(0, "0")
            entry.grid(row=i + 1, column=2, padx=5)

            entry.bind(
                "<Return>",
                lambda event: self.update_from_entries()
            )

            self.rgb_entries.append(entry)

        # Color preview
        self.color_preview = tk.Label(
            led_frame,
            text="COLOR PREVIEW",
            bg="#000000",
            fg="white",
            height=3
        )
        self.color_preview.grid(
            row=1, column=3, rowspan=3,
            padx=15, sticky="nsew"
        )

        led_buttons = tk.Frame(led_frame)
        led_buttons.grid(
            row=4, column=0, columnspan=4,
            pady=10
        )

        tk.Button(
            led_buttons,
            text="Choose Color",
            command=self.choose_color
        ).pack(side=tk.LEFT, padx=5)

        tk.Button(
            led_buttons,
            text="Send LED",
            command=self.send_led
        ).pack(side=tk.LEFT, padx=5)

        tk.Button(
            led_buttons,
            text="LED OFF",
            command=self.led_off
        ).pack(side=tk.LEFT, padx=5)

        # Quick commands
        quick_frame = tk.Frame(root, padx=10, pady=5)
        quick_frame.pack(fill=tk.X)

        tk.Label(
            quick_frame,
            text="Quick Send:"
        ).pack(side=tk.LEFT)

        tk.Button(
            quick_frame,
            text="PING",
            command=lambda: self.send_raw(b"\x01")
        ).pack(side=tk.LEFT, padx=5)

        tk.Button(
            quick_frame,
            text="INFO",
            command=lambda: self.send_raw(b"INFO")
        ).pack(side=tk.LEFT, padx=5)

        # Manual send
        send_frame = tk.Frame(root, padx=10, pady=8)
        send_frame.pack(fill=tk.X)

        self.mode_var = tk.StringVar(value="HEX")

        tk.Radiobutton(
            send_frame,
            text="HEX",
            variable=self.mode_var,
            value="HEX"
        ).pack(side=tk.LEFT)

        tk.Radiobutton(
            send_frame,
            text="ASCII",
            variable=self.mode_var,
            value="ASCII"
        ).pack(side=tk.LEFT)

        self.msg_entry = tk.Entry(
            send_frame,
            font=("Consolas", 10)
        )
        self.msg_entry.insert(0, "AA 55 01 00 FF 00 00 55 AA")
        self.msg_entry.pack(
            side=tk.LEFT,
            fill=tk.X,
            expand=True,
            padx=5
        )

        self.msg_entry.bind(
            "<Return>",
            lambda event: self.on_send_click()
        )

        tk.Button(
            send_frame,
            text="Send",
            command=self.on_send_click
        ).pack(side=tk.LEFT)

        # Logs
        log_frame = tk.Frame(root, padx=10, pady=5)
        log_frame.pack(fill=tk.BOTH, expand=True)

        self.log_area = scrolledtext.ScrolledText(
            log_frame,
            state=tk.DISABLED,
            font=("Consolas", 10)
        )
        self.log_area.pack(fill=tk.BOTH, expand=True)

        tk.Button(
            root,
            text="Clear Log",
            command=self.clear_log
        ).pack(pady=5)

        self.root.protocol(
            "WM_DELETE_WINDOW",
            self.on_close
        )

    # Logging

    def log(self, text):

        timestamp = datetime.now().strftime("%H:%M:%S.%f")[:-3]

        self.log_area.config(state=tk.NORMAL)
        self.log_area.insert(
            tk.END,
            f"[{timestamp}] {text}\n"
        )
        self.log_area.see(tk.END)
        self.log_area.config(state=tk.DISABLED)

    def clear_log(self):

        self.log_area.config(state=tk.NORMAL)
        self.log_area.delete("1.0", tk.END)
        self.log_area.config(state=tk.DISABLED)

    # Connection

    def toggle_connection(self):

        if self.connected:
            self.disconnect()
        elif self.reconnect_in_progress:
            self.disconnect()
        else:
            self.connect()

    def connect(self):

        if self.reconnect_in_progress:
            return

        ip = self.ip_entry.get().strip()

        try:
            port = int(self.port_entry.get().strip())
            if not 1 <= port <= 65535:
                raise ValueError
        except ValueError:
            messagebox.showerror(
                "Invalid Port",
                "Enter a valid port between 1 and 65535."
            )
            return

        self.server_ip = ip
        self.server_port = port
        self.manual_disconnect = False

        sock = None
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.settimeout(3)
            sock.connect((ip, port))
            sock.settimeout(None)

            self.sock = sock
            self.connected = True
            self.connect_btn.config(text="Disconnect")
            self.log(f"Connected to {ip}:{port}")

            threading.Thread(
                target=self.receive_loop,
                args=(sock,),
                daemon=True
            ).start()

        except Exception as e:
            self.log(f"Connection failed: {e}")
            if sock:
                sock.close()

    def _close_socket(self, sock):

        if sock:
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

            try:
                sock.close()
            except OSError:
                pass

    def disconnect(self):

        # A user-requested disconnect must never trigger auto-reconnect.
        self.manual_disconnect = True
        self.connected = False

        sock = self.sock
        self.sock = None
        self._close_socket(sock)

        if not self.reconnect_in_progress:
            self.connect_btn.config(text="Connect", state=tk.NORMAL)

        self.log("Disconnected")

    def handle_connection_lost(self, sock, reason):

        # Ignore stale receive threads and intentional disconnects.
        if sock is not self.sock or self.manual_disconnect:
            return

        self.log(reason)
        self.connected = False
        self.sock = None
        self._close_socket(sock)

        if not self.reconnect_in_progress:
            self.reconnect_in_progress = True
            self.connect_btn.config(text="Reconnecting...", state=tk.DISABLED)

            threading.Thread(
                target=self.reconnect_loop,
                daemon=True
            ).start()

    def reconnect_loop(self):

        ip = self.server_ip
        port = self.server_port

        for attempt in range(1, self.reconnect_max_tries + 1):

            if self.manual_disconnect:
                break

            self.root.after(
                0,
                lambda n=attempt: self.log(
                    f"Reconnect attempt {n}/{self.reconnect_max_tries}..."
                )
            )

            sock = None
            try:
                sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                sock.settimeout(3)
                sock.connect((ip, port))
                sock.settimeout(None)

                # The user may have cancelled while connect() was in progress.
                if self.manual_disconnect:
                    self._close_socket(sock)
                    break

                self.sock = sock
                self.connected = True
                self.reconnect_in_progress = False

                self.root.after(
                    0,
                    lambda: self.connect_btn.config(
                        text="Disconnect",
                        state=tk.NORMAL
                    )
                )
                self.root.after(
                    0,
                    lambda: self.log(f"Reconnected to {ip}:{port}")
                )

                threading.Thread(
                    target=self.receive_loop,
                    args=(sock,),
                    daemon=True
                ).start()
                return

            except OSError as e:
                if sock:
                    self._close_socket(sock)

                self.root.after(
                    0,
                    lambda n=attempt, err=str(e): self.log(
                        f"Reconnect attempt {n} failed: {err}"
                    )
                )

                if attempt < self.reconnect_max_tries and not self.manual_disconnect:
                    # Event.wait() allows the retry loop to be cancelled promptly.
                    threading.Event().wait(self.reconnect_delay)

        self.reconnect_in_progress = False

        if not self.manual_disconnect:
            self.root.after(
                0,
                lambda: self.connect_btn.config(
                    text="Connect",
                    state=tk.NORMAL
                )
            )
            self.root.after(
                0,
                lambda: self.log(
                    f"Reconnect failed after {self.reconnect_max_tries} attempts."
                )
            )

    def on_close(self):

        self.disconnect()
        self.root.destroy()

    # Receive

    def receive_loop(self, sock):

        while self.connected and sock is self.sock:

            try:
                data = sock.recv(1024)

                if not data:
                    self.root.after(
                        0,
                        lambda s=sock: self.handle_connection_lost(
                            s, "Server closed connection"
                        )
                    )
                    break

                hex_str = " ".join(f"{b:02X}" for b in data)
                ascii_str = data.decode("utf-8", errors="replace")

                self.root.after(
                    0,
                    lambda h=hex_str, a=ascii_str, n=len(data):
                    self.log(
                        f"RX ({n}B) | HEX: {h} | ASCII: {a!r}"
                    )
                )

            except OSError as e:
                self.root.after(
                    0,
                    lambda s=sock, err=str(e): self.handle_connection_lost(
                        s, f"TCP receive error: {err}"
                    )
                )
                break

    # Transmit

    def send_raw(self, payload):

        if not self.connected or not self.sock:

            self.log("Not connected.")
            return

        try:

            sock = self.sock
            sock.sendall(payload)

            hex_str = " ".join(
                f"{b:02X}" for b in payload
            )

            self.log(
                f"TX ({len(payload)}B) | HEX: {hex_str}"
            )

        except OSError as e:

            self.log(f"Send error: {e}")
            sock = self.sock
            if sock:
                self.handle_connection_lost(
                    sock, f"TCP send error: {e}"
                )

    # RGB LED Setter

    def update_color_preview(self, event=None):

        r, g, b = [
            var.get() for var in self.rgb_vars
        ]

        color = f"#{r:02X}{g:02X}{b:02X}"

        brightness = (
            r * 299 + g * 587 + b * 114
        ) // 1000

        text_color = (
            "black" if brightness > 128 else "white"
        )

        self.color_preview.config(
            bg=color,
            fg=text_color
        )

        for entry, value in zip(
            self.rgb_entries,
            (r, g, b)
        ):

            entry.delete(0, tk.END)
            entry.insert(0, str(value))

    def update_from_entries(self):

        try:

            values = [
                int(entry.get())
                for entry in self.rgb_entries
            ]

            if not all(0 <= v <= 255 for v in values):
                raise ValueError

            for var, value in zip(
                self.rgb_vars,
                values
            ):
                var.set(value)

            self.update_color_preview()

        except ValueError:

            messagebox.showerror(
                "Invalid RGB",
                "RGB values must be between 0 and 255."
            )

    def choose_color(self):

        color = colorchooser.askcolor(
            title="Choose LED Color"
        )

        if color[0] is None:
            return

        r, g, b = map(int, color[0])

        for var, value in zip(
            self.rgb_vars,
            (r, g, b)
        ):
            var.set(value)

        self.update_color_preview()

    def build_rgb_packet(self, led_id, r, g, b):

        return bytes([
            *HEADER,
            CMD_SET_RGB,
            led_id,
            r,
            g,
            b,
            *FOOTER
        ])

    def send_led(self):

        try:

            led_id = int(self.led_index.get())

            values = [
                int(entry.get())
                for entry in self.rgb_entries
            ]

            r, g, b = values

            if not 0 <= led_id <= 255:
                raise ValueError("LED index must be 0-255")

            if not all(0 <= v <= 255 for v in values):
                raise ValueError("RGB values must be 0-255")

        except ValueError as e:

            messagebox.showerror(
                "Invalid Input",
                str(e)
            )
            return

        packet = self.build_rgb_packet(
            led_id, r, g, b
        )

        self.send_raw(packet)

    def led_off(self):

        try:
            led_id = int(self.led_index.get())

            if not 0 <= led_id <= 255:
                raise ValueError

        except ValueError:

            messagebox.showerror(
                "Invalid LED Index",
                "LED index must be 0-255."
            )
            return

        packet = self.build_rgb_packet(
            led_id, 0, 0, 0
        )

        self.send_raw(packet)

        for var in self.rgb_vars:
            var.set(0)

        self.update_color_preview()

    # Manual transmission

    def on_send_click(self):

        raw_text = self.msg_entry.get().strip()

        if not raw_text:
            return

        if self.mode_var.get() == "HEX":

            try:

                cleaned = (
                    raw_text
                    .replace("0x", "")
                    .replace("0X", "")
                )

                payload = bytes.fromhex(cleaned)

            except ValueError:

                messagebox.showerror(
                    "Invalid Hex",
                    "Enter valid hex bytes."
                )
                return

        else:

            payload = raw_text.encode("utf-8")

        self.send_raw(payload)


if __name__ == "__main__":

    root = tk.Tk()

    app = EspTcpClientApp(root)

    root.mainloop()
