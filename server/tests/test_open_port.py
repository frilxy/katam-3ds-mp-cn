"""--open-port against simulated routers on loopback: good, limited, broken and hostile."""
import os
import signal
import socket
import time
import unittest
from concurrent.futures import ThreadPoolExecutor

from helpers import *
from helpers import Server, ks, scratch_folder, udp_socket
from igdsim import FakeRouter

PORT = 27885


def at_once(function, cases):
    """Run function(case) for all cases in parallel; raises the first failure."""
    with ThreadPoolExecutor(8) as pool:
        list(pool.map(function, cases))


class Case(unittest.TestCase):
    def setUp(self):
        for name, value in (("SSDP_WAIT", 0.3), ("HTTP_TIMEOUT", 0.5),
                            ("ASK_WAITS", (0.1, 0.2))):
            self.addCleanup(setattr, ks, name, getattr(ks, name))
            setattr(ks, name, value)
        self.lines = []

    def opener(self, router, lines=None):
        return ks.PortOpener("127.0.0.1", "127.0.0.1", PORT,
                             (self.lines if lines is None else lines).append,
                             router.pmp_port, [("127.0.0.1", router.ssdp_port)])

    def text(self):
        return ks.for_console("\n".join(self.lines))


class Opening(Case):
    def test_each_way_opens_renews_and_closes(self):
        for way in ("pcp", "pmp", "upnp"):
            with self.subTest(way), FakeRouter((way,)) as router:
                self.lines.clear()
                opener = self.opener(router)
                self.assertEqual(opener.open(), 1800)
                self.assertEqual(router.forwards, {PORT: PORT})
                self.assertEqual(router.rules[PORT][3], 3600)       # a limited lease
                self.assertIn("opened UDP port 27885", self.text())
                self.assertIn("type this address on the 3DS: 8.8.4.4", self.text())
                said = len(self.lines)
                self.assertEqual(opener.renew(), 1800)
                self.assertEqual(len(self.lines), said)             # renewing is quiet
                opener.close()
                self.assertEqual((router.forwards, router.rules), ({}, {}))
                self.assertIn("closed the port again", self.text())

    def test_pcp_asks_for_this_port_or_none(self):
        with FakeRouter(("pcp",)) as router:
            self.opener(router).open()
            self.assertTrue(router.this_port_or_none)

    def test_new_public_address_is_announced(self):
        with FakeRouter(("upnp",)) as router:
            opener = self.opener(router)
            opener.open()
            router.public = "1.1.1.1"
            opener.renew()
            self.assertIn("address on the 3DS: 1.1.1.1", ks.for_console(self.lines[-1]))
            self.assertNotIn("1.1.1.1", ks.for_file("\n".join(self.lines)))

    def test_router_that_stops_answering(self):
        router = FakeRouter(("upnp",))
        opener = self.opener(router)
        opener.open()
        router.stop()
        self.assertEqual(opener.renew(), ks.RETRY_AFTER)
        self.assertIn("did not renew", self.lines[-1])
        opener.close()
        self.assertIn("within an hour", self.lines[-1])

    def test_only_our_own_port_and_machine(self):
        with FakeRouter(("upnp",)) as router:
            opener = self.opener(router)
            opener.open()
            opener.close()
            for name, args in router.actions:
                self.assertEqual(args.get("NewExternalPort", str(PORT)), str(PORT))
                self.assertEqual(args.get("NewProtocol", "UDP"), "UDP")
                self.assertEqual(args.get("NewInternalClient", "127.0.0.1"), "127.0.0.1")
        with FakeRouter(("pcp", "pmp"), twist="refuse") as router:
            self.opener(router).open()
            self.assertTrue(router.actions)
            self.assertEqual({a[1:3] for a in router.actions}, {(PORT, PORT)})

    def test_another_machines_rule_is_never_replaced(self):
        for way in ("pcp", "pmp", "upnp"):
            with self.subTest(way), FakeRouter((way,)) as router:
                self.lines.clear()
                router.set_rule(PORT, "192.168.1.77", 5000, "xbox", 0)
                opener = self.opener(router)
                self.assertIsNone(opener.open())
                opener.close()
                self.assertEqual(router.rules, {PORT: ["192.168.1.77", 5000, "xbox", 0]})
                self.assertIn("refused to open the port: the port is already", self.text())
                self.assertNotIn("AddPortMapping", [a[0] for a in router.actions])

    def test_a_rule_made_by_hand_is_used_and_left_alone(self):
        with FakeRouter(("upnp",)) as router:
            router.set_rule(PORT, "127.0.0.1", PORT, "my rule", 0)
            opener = self.opener(router)
            self.assertTrue(opener.open())
            opener.renew()
            opener.close()
            self.assertEqual(router.rules, {PORT: ["127.0.0.1", PORT, "my rule", 0]})
            self.assertIn("has a rule for UDP port", self.text())

    def test_our_rule_from_a_crash_is_taken_over(self):
        with FakeRouter(("upnp",)) as router:
            router.set_rule(PORT, "127.0.0.1", PORT, ks.OUR_LABEL, 900)
            opener = self.opener(router)
            opener.open()
            self.assertEqual(router.rules[PORT][3], 3600)
            opener.close()
            self.assertEqual(router.rules, {})

    def test_falls_through_to_the_way_that_works(self):
        with FakeRouter(("pmp", "upnp"), twist="pmp garbage") as router:
            self.assertTrue(self.opener(router).open())
            self.assertIn("AddPortMapping", [a[0] for a in router.actions])

    def test_nothing_there(self):
        with FakeRouter(()) as router:
            self.assertIsNone(self.opener(router).open())
        self.assertIn("does not support", self.text())
        self.assertIn("The server works", self.text())


class OutsideAddress(Case):
    def test_addresses(self):
        for ip, expected in (
                ("8.8.8.8", "type this address on the 3DS: 8.8.8.8"),
                ("100.64.0.1", "shares one public address"), ("100.127.9.9", "CANNOT"),
                ("192.168.1.2", "Another router"), ("10.0.0.1", "CANNOT"),
                ("172.20.0.1", "CANNOT"), ("169.254.1.1", "CANNOT"), ("127.0.0.1", "CANNOT"),
                ("224.0.0.1", "CANNOT"), ("0.0.0.0", "did not say"), ("", "did not say"),
                (None, "did not say"), ("1.2.3", "did not say"), ("evil\nline", "did not say")):
            with self.subTest(ip):
                self.assertIn(expected, ks.for_console("\n".join(ks.describe_outside(ip))))

    def test_gateway_must_be_a_home_router(self):
        for ip, home in (("192.168.0.1", True), ("10.1.1.1", True), ("172.31.0.1", True),
                         ("172.32.0.1", False), ("8.8.8.8", False), ("100.64.0.1", False)):
            self.assertEqual(ks.is_home_address(ip), home)

    def test_missing_address_still_opens(self):
        with FakeRouter(("upnp",), twist="no address") as router:
            self.assertTrue(self.opener(router).open())
        self.assertIn("did not say what its public address is", self.text())


class HostileRouters(Case):
    def test_none_of_them_causes_harm(self):
        """Each must end quickly, without an error, without contacting another host."""
        refused = {"refuse": "does not allow", "permanent only": "permanent openings",
                   "conflict": "already forwarded", "broken error": "error"}
        twists = ["location elsewhere", "location user", "location file", "location junk",
                  "ssdp garbage", "http silent", "http garbage", "http endless", "http drip",
                  "redirect", "bad chunks", "control elsewhere", "control other port host",
                  "header injection", "entity bomb", "external entity", "hidden entity",
                  "not xml", "deep xml", "huge", "no service", "liar"] + list(refused)

        def check(twist):
            lines = []
            with FakeRouter(("upnp",), twist=twist) as router:
                begin = time.monotonic()
                opener = self.opener(router, lines)
                self.assertIsNone(opener.open(), twist)
                opener.close()
                self.assertLess(time.monotonic() - begin, 4, twist)
                self.assertIn(refused.get(twist, "does not support"), "".join(lines), twist)
                self.assertNotIn("6.6.6.6", "".join(lines))
                time.sleep(0.03)
                self.assertEqual((router.elsewhere, router.rules), (0, {}), twist)
        at_once(check, twists)

    def test_only_urls_on_the_router_are_accepted(self):
        upnp = ks.Upnp("192.168.1.1", "192.168.1.20", PORT, 5351, ())
        self.assertEqual(upnp.local_url("http://192.168.1.1:49000/a?b=1"), (49000, "/a?b=1"))
        self.assertEqual(upnp.local_url("http://192.168.1.1"), (80, "/"))
        for url in ("https://192.168.1.1/a", "ftp://192.168.1.1/a", "//192.168.1.1/a", "/a", "",
                    "http://192.168.1.2/a", "http://192.168.1.1.example.com/a",
                    "http://192.168.1.1@example.com/a", "http://x@192.168.1.1/a",
                    "http://3232235777/a", "http://192.168.1.1/a b", "http://192.168.1.1:99999/"):
            with self.subTest(url), self.assertRaises((ks.NotSupported, ValueError)):
                upnp.local_url(url)

    def test_chunked_replies_work(self):
        with FakeRouter(("upnp",), twist="chunked") as router:
            self.assertTrue(self.opener(router).open())

    def test_bad_pcp_and_pmp_replies(self):
        def check(case):
            lines = []
            with FakeRouter((case[0],), twist=case[1]) as router:
                self.assertIsNone(self.opener(router, lines).open(), case)
                self.assertIn("does not support", "".join(lines), case)
        at_once(check, (("pcp", "pcp wrong nonce"), ("pcp", "pmp short"), ("pmp", "pmp short"),
                        ("pmp", "pmp garbage"), ("pcp", "pmp wrong sender"),
                        ("pmp", "pmp wrong sender"), ("pmp", "zero lifetime")))

    def test_refusals_and_floods(self):
        for way in ("pcp", "pmp"):
            with FakeRouter((way,), twist="refuse") as router:
                self.lines.clear()
                self.assertIsNone(self.opener(router).open())
                self.assertIn("does not allow", self.text())
        with FakeRouter(("pmp",), twist="pmp flood") as router:
            self.assertTrue(self.opener(router).open())


class WholeProgram(unittest.TestCase):
    def start(self, router, *args):
        return Server("--open-port", "--test-router", router.argument(), *args)

    def wait_for(self, condition, what):
        end = time.monotonic() + 15
        while not condition():
            self.assertLess(time.monotonic(), end, "waited too long for " + what)
            time.sleep(0.02)

    def test_open_and_close(self):
        with FakeRouter(("upnp",)) as router, scratch_folder() as folder:
            log = os.path.join(folder, "x.log")
            server = self.start(router, "--log", log)
            try:
                self.assertIn("Asking your router", server.text())
                self.wait_for(lambda: "8.8.4.4" in server.text(), "the address")
                self.assertEqual(router.forwards, {server.port: server.port})
            finally:
                self.assertEqual(server.stop(), 0)
            self.assertEqual(router.rules, {})
            self.assertIn("closed the port again", server.text())
            with open(log) as f:
                self.assertNotIn("8.8.4.4", f.read())

    def test_port_is_closed_even_if_the_server_is_killed(self):
        with FakeRouter(("pcp",)) as router:
            server = self.start(router)
            try:
                self.wait_for(lambda: router.rules, "the rule")
                time.sleep(0.2)
            finally:
                server.stop(signal.SIGKILL)
            self.wait_for(lambda: not router.rules, "the port to close")

    def test_failure_does_not_stop_the_server(self):
        def check(case):
            with FakeRouter(case[0], twist=case[1]) as router:
                server = self.start(router)
                try:
                    with udp_socket() as s:
                        s.settimeout(2)
                        s.sendto(hello(1), ("127.0.0.1", server.port))      # at once
                        self.assertEqual(s.recv(2048)[5], WELCOME)
                        self.wait_for(lambda: "The server works" in server.text(), "the result")
                        s.sendto(hello(2), ("127.0.0.1", server.port))      # and afterwards
                        while s.recv(2048)[5] != WELCOME:
                            pass
                finally:
                    self.assertEqual(server.stop(), 0)
                self.assertNotIn("Traceback", server.text())
        at_once(check, (((), ""), (("upnp",), "refuse"), (("upnp",), "http drip")))

    def test_broken_helper(self):
        server = Server("--open-port", "--test-router", "nonsense")
        try:
            self.wait_for(lambda: "Could not ask the router" in server.text(), "the message")
            with udp_socket() as s:
                s.settimeout(2)
                s.sendto(hello(1), ("127.0.0.1", server.port))
                self.assertEqual(s.recv(2048)[5], WELCOME)
        finally:
            self.assertEqual(server.stop(), 0)

    def test_off_by_default(self):
        server = Server()
        server.stop()
        self.assertNotIn("Asking your router", server.text())


if __name__ == "__main__":
    unittest.main()
