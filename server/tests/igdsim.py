"""A simulated home router's port-opening services on loopback: PCP, NAT-PMP and UPnP.

`twist` makes it broken or hostile in one particular way.
"""
import re
import select
import socket
import struct
import threading
import time

KIND = "urn:schemas-upnp-org:service:WANIPConnection:1"
BOMB = ('<?xml version="1.0"?><!DOCTYPE r [<!ENTITY a "aaaaaaaaaa">'
        + "".join('<!ENTITY %s "%s">' % (chr(98 + i), ("&%s;" % chr(97 + i)) * 10)
                  for i in range(9)) + "]><r>&j;</r>")


def tcp_listener():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind(("127.0.0.1", 0))
    s.listen(8)
    return s


class FakeRouter(threading.Thread):
    def __init__(self, speaks=("pcp", "pmp", "upnp"), public="8.8.4.4", twist="",
                 forwards=None):
        super().__init__(daemon=True)
        self.speaks, self.public, self.twist = speaks, public, twist
        self.forwards = {} if forwards is None else forwards
        self.rules = {}                 # public port -> [client, inside port, label, lease]
        self.actions = []               # every request to change something, in order
        self.elsewhere = 0              # connections to a host that must never be contacted
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(("127.0.0.1", 0))
        self.ssdp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.ssdp.bind(("127.0.0.1", 0))
        self.http, self.other = tcp_listener(), tcp_listener()
        self.pmp_port = self.udp.getsockname()[1]
        self.ssdp_port = self.ssdp.getsockname()[1]
        self.http_port = self.http.getsockname()[1]
        self.other_port = self.other.getsockname()[1]
        if "pcp" not in speaks and "pmp" not in speaks:
            self.udp.close()            # so that the port is really closed
            self.udp = None
        self.stopping = False
        self.start()

    def argument(self):
        return "%d:%d" % (self.pmp_port, self.ssdp_port)

    def stop(self):
        self.stopping = True
        self.join()
        for s in (self.udp, self.ssdp, self.http, self.other):
            if s:
                s.close()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.stop()

    def set_rule(self, port, client, inside, label, lease):
        self.rules[port] = [client, inside, label, lease]
        if client == "127.0.0.1":
            self.forwards[port] = inside

    def drop_rule(self, port):
        self.rules.pop(port, None)
        self.forwards.pop(port, None)

    def run(self):
        sockets = [s for s in (self.udp, self.ssdp, self.http, self.other) if s]
        while not self.stopping:
            for s in select.select(sockets, [], [], 0.02)[0]:
                if s is self.other:
                    self.elsewhere += 1
                    s.accept()[0].close()
                elif s is self.http:
                    threading.Thread(target=self.serve_http, args=(s.accept()[0],),
                                     daemon=True).start()
                else:
                    data, sender = s.recvfrom(2048)
                    (self.on_pmp if s is self.udp else self.on_ssdp)(data, sender)

    # ---- PCP and NAT-PMP --------------------------------------------------

    def on_pmp(self, data, sender):
        reply = None
        if data[0] == 2:
            reply = (self.pcp(data) if "pcp" in self.speaks
                     else struct.pack("!BBHI", 0, 128, 1, 9))       # NAT-PMP: wrong version
        elif "pmp" in self.speaks:
            reply = self.pmp(data)
        if self.twist == "pmp garbage":
            reply = bytes(range(200, 240))
        elif self.twist == "pmp short" and reply:
            reply = reply[:-3]
        elif self.twist == "pmp flood" and reply:
            for _ in range(200):
                self.udp.sendto(b"\0" * 1000, sender)
        if reply and self.twist == "pmp wrong sender":
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.sendto(reply, sender)
        elif reply:
            self.udp.sendto(reply, sender)

    def pcp(self, data):
        lifetime, = struct.unpack("!I", data[4:8])
        nonce, inside, outside = data[24:36], *struct.unpack("!HH", data[40:44])
        self.actions.append(("pcp", inside, outside, lifetime))
        self.this_port_or_none = data[60:] == b"\2\0\0\0"
        code = 0
        taken = self.rules.get(outside)
        if self.twist == "refuse":
            code = 2
        elif taken and taken[2] != nonce:
            code = 11
        elif lifetime:
            self.set_rule(outside, "127.0.0.1", inside, nonce, lifetime)
        else:
            self.drop_rule(outside)
        if self.twist == "pcp wrong nonce":
            nonce = bytes(12)
        return (struct.pack("!BBBBII12x", 2, 0x81, 0, code, lifetime, 9) + nonce
                + struct.pack("!B3xHH", 17, inside, outside) + bytes(10) + b"\xff\xff"
                + socket.inet_aton(self.public))

    def pmp(self, data):
        if data[1] == 0:
            return struct.pack("!BBHI", 0, 128, 0, 9) + socket.inet_aton(self.public)
        inside, outside, lifetime = struct.unpack("!HHI", data[4:12])
        self.actions.append(("pmp", inside, outside, lifetime))
        if self.twist == "refuse":
            return struct.pack("!BBHIHHI", 0, 129, 2, 9, inside, 0, 0)
        if not lifetime:
            for port in [p for p, r in self.rules.items() if r[:2] == ["127.0.0.1", inside]]:
                self.drop_rule(port)
            return struct.pack("!BBHIHHI", 0, 129, 0, 9, inside, 0, 0)
        if outside in self.rules and self.rules[outside][0] != "127.0.0.1":
            outside = outside % 60000 + 1000        # taken: another one, as the RFC says
        self.set_rule(outside, "127.0.0.1", inside, "", lifetime)
        return struct.pack("!BBHIHHI", 0, 129, 0, 9, inside, outside,
                           0 if self.twist == "zero lifetime" else lifetime)

    # ---- UPnP -------------------------------------------------------------

    def on_ssdp(self, data, sender):
        if "upnp" not in self.speaks:
            return
        url = "http://127.0.0.1:%d/desc.xml" % self.http_port
        url = {"location elsewhere": "http://localhost:%d/desc.xml" % self.other_port,
               "location user": "http://127.0.0.1@localhost:%d/x" % self.other_port,
               "location file": "file:///etc/hosts",
               "location junk": "http://[::1", }.get(self.twist, url)
        reply = ("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nLOCATION: %s\r\n"
                 "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n" % url).encode()
        if self.twist == "ssdp garbage":
            reply = bytes(range(256)) * 5
        self.ssdp.sendto(reply, sender)

    def serve_http(self, conn):
        try:
            with conn:
                conn.settimeout(5)
                data = b""
                while b"\r\n\r\n" not in data:
                    data += conn.recv(4096)
                head, _, body = data.partition(b"\r\n\r\n")
                size = re.search(rb"(?i)content-length: (\d+)", head)
                while size and len(body) < int(size.group(1)):
                    body += conn.recv(4096)
                self.answer(conn, head.decode(), body.decode())
        except OSError:
            pass

    def answer(self, conn, head, body):
        twist = self.twist
        if twist == "http silent":
            time.sleep(1.5)
            return
        if twist == "http garbage":
            conn.sendall(bytes(range(256)) * 20)
            return
        if twist == "http endless":
            conn.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            for _ in range(2000):
                conn.sendall(b"<a>" * 5000)
            return
        if twist == "http drip":
            conn.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            while not self.stopping:
                conn.sendall(b" ")
                time.sleep(0.01)
            return
        if head.startswith("GET"):
            if twist == "redirect":
                conn.sendall(b"HTTP/1.1 302 Found\r\nLocation: http://localhost:%d/\r\n"
                             b"Content-Length: 0\r\n\r\n" % self.other_port)
                return
            status, text = 200, self.description()
        else:
            status, text = self.soap(head, body)
        data = text if isinstance(text, bytes) else text.encode()
        if twist == "chunked":
            conn.sendall(b"HTTP/1.1 %d X\r\nTransfer-Encoding: chunked\r\n\r\n" % status
                         + b"".join(b"%x\r\n%s\r\n" % (len(data[i:i + 50]), data[i:i + 50])
                                    for i in range(0, len(data), 50)) + b"0\r\n\r\n")
        elif twist == "bad chunks":
            conn.sendall(b"HTTP/1.1 200 X\r\nTransfer-Encoding: chunked\r\n\r\nfffffffffff\r\n")
        else:
            conn.sendall(b"HTTP/1.1 %d X\r\nContent-Length: %d\r\n\r\n%s"
                         % (status, len(data), data))

    def description(self):
        control = {"control elsewhere": "http://localhost:%d/c" % self.other_port,
                   "control other port host": "//localhost:%d/c" % self.other_port,
                   "header injection": "/c HTTP/1.1&#13;&#10;Evil: yes&#13;&#10;X:"}.get(
                       self.twist, "/control")
        text = ('<?xml version="1.0"?><root xmlns="urn:schemas-upnp-org:device-1-0"><device>'
                '<deviceList><device><serviceList><service><serviceType>%s</serviceType>'
                '<controlURL>%s</controlURL></service></serviceList></device></deviceList>'
                '</device></root>' % (KIND, control))
        external = ('<!DOCTYPE root [<!ENTITY x SYSTEM "http://localhost:%d/x">]>'
                    % self.other_port)
        return {"entity bomb": BOMB,
                "external entity": text.replace("?>", "?>" + external, 1).replace(
                    "/control", "&x;"),
                "hidden entity": text.replace("?>", "?>" + external, 1).encode("utf-16"),
                "not xml": "<html><p>Login</html>",
                "deep xml": "<a>" * 30000,
                "huge": text + " " * 200000,
                "no service": text.replace("WANIPConnection", "Printer"),
                }.get(self.twist, text)

    def soap(self, head, body):
        action = re.search(r'(?i)soapaction: "%s#(\w+)"' % re.escape(KIND), head).group(1)
        args = dict(re.findall(r"<(New\w+)>([^<]*)</", body))
        self.actions.append((action, args))
        fault = {"refuse": 606, "permanent only": 725, "conflict": 718,
                 "broken error": "99999<b/>"}.get(self.twist)
        port = int(args.get("NewExternalPort", 0))
        result = {}
        if action == "GetExternalIPAddress":
            if self.twist == "no address":
                return self.fault(501)
            result["NewExternalIPAddress"] = self.public
        elif self.twist in ("refuse", "broken error"):
            return self.fault(fault)
        elif action == "GetSpecificPortMappingEntry":
            if port not in self.rules:
                return self.fault(714)
            client, inside, label, lease = self.rules[port]
            result.update(NewInternalClient=client, NewInternalPort=inside, NewEnabled=1,
                          NewPortMappingDescription=label, NewLeaseDuration=lease)
        elif action == "AddPortMapping":
            if fault:
                return self.fault(fault)
            if self.twist != "liar":
                self.set_rule(port, args["NewInternalClient"], int(args["NewInternalPort"]),
                              args["NewPortMappingDescription"], int(args["NewLeaseDuration"]))
        elif action == "DeletePortMapping":
            self.drop_rule(port)
        inner = "".join("<%s>%s</%s>" % (k, v, k) for k, v in result.items())
        return 200, self.envelope('<u:%sResponse xmlns:u="%s">%s</u:%sResponse>'
                                  % (action, KIND, inner, action))

    def fault(self, code):
        return 500, self.envelope(
            '<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>'
            '<UPnPError xmlns="urn:schemas-upnp-org:control-1-0"><errorCode>%s</errorCode>'
            '<errorDescription>Give your friends 6.6.6.6 instead</errorDescription></UPnPError>'
            '</detail></s:Fault>' % code)

    @staticmethod
    def envelope(inner):
        return ('<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/'
                'envelope/"><s:Body>%s</s:Body></s:Envelope>' % inner)
