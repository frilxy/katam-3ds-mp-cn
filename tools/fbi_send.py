#!/usr/bin/env python3
"""Send a .cia to FBI: Remote Install > Receive URLs over the network.

usage: fbi_send.py CONSOLE_IP FILE.cia

Serves that one file, only to that console, and stops when FBI is finished.
"""
import argparse
import http.server
import ipaddress
import os
import shutil
import socket
import socketserver
import struct
import sys
import threading
import urllib.parse

FBI_PORT = 5000


def make_handler(path, console):
    name = "/" + urllib.parse.quote(os.path.basename(path))

    class Handler(http.server.BaseHTTPRequestHandler):
        timeout = 60

        def reply(self, body):
            if self.client_address[0] != console or self.path != name:
                self.send_error(404)
                return
            with open(path, "rb") as f:
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(os.fstat(f.fileno()).st_size))
                self.end_headers()
                if body:
                    shutil.copyfileobj(f, self.wfile)
                    self.server.sent += 1
                    print("File sent.", flush=True)

        def do_GET(self):
            self.reply(True)

        def do_HEAD(self):
            self.reply(False)

        def log_message(self, *args):
            pass

    return Handler, name


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def server_bind(self):          # without looking up this computer's name, which takes long in some networks
        socketserver.TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address[:2]


def main():
    p = argparse.ArgumentParser(description="Send a .cia to FBI over the local network.")
    p.add_argument("console", help="address shown by FBI")
    p.add_argument("file")
    p.add_argument("--timeout", type=float, default=300, help="seconds to wait for FBI")
    p.add_argument("--fbi-port", type=int, default=FBI_PORT, help=argparse.SUPPRESS)
    a = p.parse_args()
    try:
        ip = ipaddress.IPv4Address(a.console)
    except ValueError:
        p.error("CONSOLE_IP must look like 192.168.1.20")
    if not ip.is_private:
        p.error("CONSOLE_IP must be on your own network")
    if not a.file.lower().endswith(".cia") or not os.path.isfile(a.file):
        p.error("no such .cia file: " + a.file)

    try:
        fbi = socket.create_connection((a.console, a.fbi_port), timeout=10)
    except OSError as e:
        sys.exit("Cannot reach FBI (%s). Is it waiting under Receive URLs over the network?" % e)
    with fbi:
        here = fbi.getsockname()[0]
        handler, name = make_handler(os.path.abspath(a.file), a.console)
        with Server((here, 0), handler) as httpd:
            httpd.sent = 0
            threading.Thread(target=httpd.serve_forever, daemon=True).start()
            url = ("%s:%d%s" % (here, httpd.server_port, name)).encode()
            fbi.sendall(struct.pack("!L", len(url)) + url)
            print("Offered to FBI. Confirm the install on the console.", flush=True)
            fbi.settimeout(a.timeout)
            try:
                fbi.recv(1)  # FBI answers or closes when it is finished
            except socket.timeout:
                sys.exit("FBI did not finish in time.")
            except OSError:
                pass
            sent = httpd.sent
            httpd.shutdown()
    if not sent:
        sys.exit("FBI closed the connection without downloading the file.")
    print("FBI is finished.")


if __name__ == "__main__":
    main()
