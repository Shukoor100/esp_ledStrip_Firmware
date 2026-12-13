#!/usr/bin/env python3
"""
Client for the ESP32-C3 LED strip firmware (HTTP API).

Manage Lua scripts stored on the board (/lfs) and control LEDs individually.
Uses only the Python standard library, so there is nothing to pip install.

Examples
--------
  python led_client.py --host 192.168.1.50 list
  python led_client.py write rainbow.lua
  python led_client.py read rainbow.lua
  python led_client.py read rainbow.lua -o copy.lua
  python led_client.py delete rainbow.lua
  python led_client.py run rainbow.lua        # stops any running script, plays this one
  python led_client.py stop                   # stop the script (add --clear to blank the strip)
  python led_client.py status                 # what is running / how the last one ended
  python led_client.py led 3 255 0 0          # LED 3 red (not allowed while a script runs)
  python led_client.py led 3 "#00ff00"        # LED 3 green (hex)
  python led_client.py range 0 9 0,0,50       # LEDs 0..9 dim blue
  python led_client.py all 0 0 0              # everything off
  python led_client.py                        # interactive shell

The host is remembered after the first use (stored in ~/.ledstrip_host),
or set the LEDSTRIP_HOST environment variable.
"""

import argparse
import json
import os
import re
import shlex
import sys
import urllib.error
import urllib.parse
import urllib.request

MAX_FILE_SIZE = 16 * 1024          # must match MAX_FILE_SIZE in script_server.cpp
NAME_RE = re.compile(r"(?!\.)[A-Za-z0-9_.-]{1,28}\.lua")   # max 32 chars incl. ".lua"
HOST_FILE = os.path.join(os.path.expanduser("~"), ".ledstrip_host")
TIMEOUT = 10


class ApiError(Exception):
    pass


# --------------------------------------------------------------------------
# HTTP client
# --------------------------------------------------------------------------
class Client:
    def __init__(self, host, port=80, timeout=TIMEOUT):
        self.base = f"http://{host}" + ("" if port == 80 else f":{port}")
        self.timeout = timeout

    def _request(self, method, path, query=None, body=None):
        url = self.base + path
        if query:
            url += "?" + urllib.parse.urlencode(query)
        req = urllib.request.Request(url, data=body, method=method)
        if body is not None:
            req.add_header("Content-Type", "text/plain")
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                return resp.status, resp.read()
        except urllib.error.HTTPError as e:
            detail = e.read().decode("utf-8", "replace").strip()
            try:
                j = json.loads(detail)
                detail = j.get("result") or j.get("error") or detail
            except (ValueError, AttributeError):
                pass
            raise ApiError(f"HTTP {e.code}: {detail or e.reason}") from None
        except urllib.error.URLError as e:
            raise ApiError(f"cannot reach {self.base}: {e.reason}") from None
        except (TimeoutError, OSError) as e:
            raise ApiError(f"connection problem: {e}") from None

    # ---- scripts ----
    def list_files(self):
        _, data = self._request("GET", "/files")
        return json.loads(data.decode("utf-8"))

    def read_file(self, name):
        _, data = self._request("GET", f"/files/{name}")
        return data

    def write_file(self, name, content):
        status, data = self._request("PUT", f"/files/{name}", body=content)
        info = json.loads(data.decode("utf-8"))
        info["created"] = status == 201
        return info

    def delete_file(self, name):
        self._request("DELETE", f"/files/{name}")

    # ---- script execution ----
    def run(self, name):
        _, data = self._request("POST", f"/run/{name}")
        return json.loads(data.decode("utf-8"))

    def stop(self, clear=False):
        _, data = self._request("POST", "/stop", query={"clear": 1} if clear else None)
        return json.loads(data.decode("utf-8"))

    def status(self):
        _, data = self._request("GET", "/status")
        return json.loads(data.decode("utf-8"))

    # ---- LEDs ----
    def set_led(self, idx, r, g, b, show=True):
        q = {"id": idx, "r": r, "g": g, "b": b}
        if not show:
            q["show"] = 0
        self._request("POST", "/led", query=q)

    def set_all(self, r, g, b):
        self._request("POST", "/led/all", query={"r": r, "g": g, "b": b})


# --------------------------------------------------------------------------
# Helpers
# --------------------------------------------------------------------------
def check_name(name):
    if not NAME_RE.fullmatch(name):
        raise ApiError(
            f"invalid script name '{name}': use letters, digits, _ - . "
            "(max 32 chars, must end in .lua, must not start with '.')"
        )
    return name


def parse_color(tokens):
    """Accepts: R G B  |  R,G,B  |  #RRGGBB  |  RRGGBB"""
    try:
        if len(tokens) == 3:
            rgb = [int(t) for t in tokens]
        elif len(tokens) == 1:
            t = tokens[0].strip()
            if "," in t:
                rgb = [int(x) for x in t.split(",")]
            else:
                t = t.lstrip("#")
                if len(t) != 6:
                    raise ValueError
                rgb = [int(t[i:i + 2], 16) for i in (0, 2, 4)]
        else:
            raise ValueError
    except ValueError:
        raise ApiError("color must be 'R G B', 'R,G,B' or '#RRGGBB'") from None
    if len(rgb) != 3 or any(not 0 <= v <= 255 for v in rgb):
        raise ApiError("color values must be 0..255")
    return rgb


def human_size(n):
    return f"{n} B" if n < 1024 else f"{n / 1024:.1f} KB"


# --------------------------------------------------------------------------
# Commands
# --------------------------------------------------------------------------
def cmd_list(c, a):
    files = c.list_files()
    if not files:
        print("(no scripts)")
        return
    width = max(len(f["name"]) for f in files)
    for f in sorted(files, key=lambda f: f["name"]):
        print(f"{f['name']:<{width}}  {human_size(f['size']):>9}")
    print(f"{len(files)} file(s)")


def cmd_read(c, a):
    name = check_name(a.name)
    data = c.read_file(name)
    if a.output:
        with open(a.output, "wb") as fh:
            fh.write(data)
        print(f"saved {len(data)} bytes to {a.output}")
    else:
        sys.stdout.write(data.decode("utf-8", "replace"))
        if not data.endswith(b"\n"):
            print()


def cmd_write(c, a):
    if a.text is not None:
        content = a.text.encode("utf-8")
        if not a.name:
            raise ApiError("--name is required when using --text")
        name = a.name
    else:
        if not a.file:
            raise ApiError("give a local file to upload, or use --text")
        try:
            with open(a.file, "rb") as fh:
                content = fh.read()
        except OSError as e:
            raise ApiError(f"cannot read {a.file}: {e.strerror}") from None
        name = a.name or os.path.basename(a.file)
    check_name(name)
    if len(content) > MAX_FILE_SIZE:
        raise ApiError(f"script is {len(content)} bytes, limit is {MAX_FILE_SIZE}")
    info = c.write_file(name, content)
    verb = "created" if info["created"] else "updated"
    print(f"{verb} {info['name']} ({info['size']} bytes)")


def cmd_delete(c, a):
    name = check_name(a.name)
    if not a.yes:
        if input(f"Delete {name}? [y/N] ").strip().lower() != "y":
            print("cancelled")
            return
    c.delete_file(name)
    print(f"deleted {name}")


def cmd_run(c, a):
    name = check_name(a.name)
    j = c.run(name)
    print(f"{name}: " + ("running" if j.get("running") else j.get("result", "done")))


def cmd_stop(c, a):
    j = c.stop(clear=a.clear)
    if j.get("was_running"):
        print(f"stopped {j.get('name', 'script')}" + (" and cleared LEDs" if a.clear else ""))
    else:
        print("nothing was running" + ("; LEDs cleared" if a.clear else ""))


def cmd_status(c, a):
    j = c.status()
    if j.get("running"):
        print(f"running: {j['name']}")
    else:
        last = f"{j['name']} -> {j['result']}" if j.get("name") else j.get("result", "idle")
        print(f"idle (last: {last})")


def cmd_led(c, a):
    r, g, b = parse_color(a.color)
    c.set_led(a.id, r, g, b, show=not a.no_show)
    print(f"LED {a.id} -> ({r}, {g}, {b})" + ("" if not a.no_show else "  [not shown yet]"))


def cmd_range(c, a):
    if a.end < a.start:
        raise ApiError("END must be >= START")
    r, g, b = parse_color(a.color)
    for i in range(a.start, a.end + 1):
        c.set_led(i, r, g, b, show=(i == a.end))   # show once, on the last one
    print(f"LEDs {a.start}..{a.end} -> ({r}, {g}, {b})")


def cmd_all(c, a):
    r, g, b = parse_color(a.color)
    c.set_all(r, g, b)
    print(f"all LEDs -> ({r}, {g}, {b})")


def cmd_off(c, a):
    c.set_all(0, 0, 0)
    print("all LEDs off")


# --------------------------------------------------------------------------
# Argument parsing
# --------------------------------------------------------------------------
def build_parser():
    p = argparse.ArgumentParser(
        description="Control the ESP32 LED strip and manage its Lua scripts.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    p.add_argument("--host", help="board IP or hostname (remembered for next time)")
    p.add_argument("--port", type=int, default=80, help="HTTP port (default 80)")
    sub = p.add_subparsers(dest="cmd")

    s = sub.add_parser("list", aliases=["ls"], help="list scripts on the board")
    s.set_defaults(func=cmd_list)

    s = sub.add_parser("read", aliases=["cat"], help="print or download a script")
    s.add_argument("name")
    s.add_argument("-o", "--output", help="save to this local file instead of printing")
    s.set_defaults(func=cmd_read)

    s = sub.add_parser("write", aliases=["put", "upload"], help="upload or overwrite a script")
    s.add_argument("file", nargs="?", help="local .lua file")
    s.add_argument("-n", "--name", help="name on the board (default: local file name)")
    s.add_argument("-t", "--text", help="upload this text instead of a file (needs --name)")
    s.set_defaults(func=cmd_write)

    s = sub.add_parser("delete", aliases=["rm"], help="delete a script")
    s.add_argument("name")
    s.add_argument("-y", "--yes", action="store_true", help="don't ask for confirmation")
    s.set_defaults(func=cmd_delete)

    s = sub.add_parser("run", aliases=["play"], help="stop any running script and play this one")
    s.add_argument("name")
    s.set_defaults(func=cmd_run)

    s = sub.add_parser("stop", help="stop the running script")
    s.add_argument("--clear", action="store_true", help="turn all LEDs off afterwards")
    s.set_defaults(func=cmd_stop)

    s = sub.add_parser("status", help="show the running script / last result")
    s.set_defaults(func=cmd_status)

    s = sub.add_parser("led", help="set one LED: led ID R G B  |  led ID '#RRGGBB'")
    s.add_argument("id", type=int)
    s.add_argument("color", nargs="+")
    s.add_argument("--no-show", action="store_true", help="queue the change without refreshing the strip")
    s.set_defaults(func=cmd_led)

    s = sub.add_parser("range", help="set LEDs START..END (inclusive) to one color")
    s.add_argument("start", type=int)
    s.add_argument("end", type=int)
    s.add_argument("color", nargs="+")
    s.set_defaults(func=cmd_range)

    s = sub.add_parser("all", help="set every LED to one color")
    s.add_argument("color", nargs="+")
    s.set_defaults(func=cmd_all)

    s = sub.add_parser("off", help="turn every LED off")
    s.set_defaults(func=cmd_off)

    return p


def resolve_host(arg_host):
    if arg_host:
        try:
            with open(HOST_FILE, "w") as fh:
                fh.write(arg_host)
        except OSError:
            pass
        return arg_host
    env = os.environ.get("LEDSTRIP_HOST")
    if env:
        return env
    try:
        with open(HOST_FILE) as fh:
            saved = fh.read().strip()
            if saved:
                return saved
    except OSError:
        pass
    return None


def run_one(client, args):
    try:
        args.func(client, args)
        return 0
    except ApiError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    except json.JSONDecodeError:
        print("error: unexpected response from board", file=sys.stderr)
        return 1


def shell(client, parser):
    print(f"Connected to {client.base}. Type a command (list, read, write, led, all, off ...), 'help', or 'exit'.")
    while True:
        try:
            line = input("led> ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            return 0
        if not line:
            continue
        if line in ("exit", "quit", "q"):
            return 0
        if line == "help":
            parser.print_help()
            continue
        try:
            args = parser.parse_args(shlex.split(line))
        except SystemExit:          # argparse already printed the problem
            continue
        except ValueError as e:
            print(f"error: {e}")
            continue
        if not getattr(args, "func", None):
            continue
        run_one(client, args)


def main():
    parser = build_parser()
    args = parser.parse_args()

    host = resolve_host(args.host)
    if not host:
        parser.error("no host known: pass --host <ip> once (or set LEDSTRIP_HOST)")
    client = Client(host, args.port)

    if not args.cmd:
        return shell(client, parser)
    return run_one(client, args)


if __name__ == "__main__":
    sys.exit(main())
