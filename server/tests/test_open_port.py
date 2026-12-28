"""--open-port against simulated routers on loopback: good, limited, broken and hostile."""
import builtins
import io
import os
import signal
import socket
import subprocess
import sys
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from unittest import mock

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
        return ks.PortOpener(("127.0.0.1", "127.0.0.1"), PORT,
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
                self.assertIn("enter this address: 8.8.4.4", self.text())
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
            self.assertIn("enter this address: 1.1.1.1", ks.for_console(self.lines[-1]))
            self.assertNotIn("1.1.1.1", ks.for_file("\n".join(self.lines)))

    def test_router_that_stops_answering(self):
        router = FakeRouter(("upnp",))
        opener = self.opener(router)
        opener.open()
        router.stop()
        self.assertEqual(opener.renew(), ks.RETRY_AFTER)
        self.assertIn("didn't keep the port open", self.lines[-1])
        opener.close()
        self.assertIn("may stay open for up to an hour", self.lines[-1])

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
                self.assertEqual(opener.open(), ks.AGAIN_AFTER)
                opener.close()
                self.assertEqual(router.rules, {PORT: ["192.168.1.77", 5000, "xbox", 0]})
                self.assertIn("didn't open the port: the port is already", self.text())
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
            self.assertEqual(self.opener(router).open(), ks.AGAIN_AFTER)
        self.assertIn("can't open ports by itself", self.text())
        self.assertIn("by hand", self.text())


class ImperfectRouters(Case):
    """Whatever the router does wrong, no open port may stay behind without a word."""

    def router(self, **replaced):
        kind = type("Router", (FakeRouter,), replaced)
        router = kind(("upnp",))
        self.addCleanup(router.stop)
        return router

    def forgetful(self):
        def set_rule(router, port, client, inside, label, lease):
            FakeRouter.set_rule(router, port, client, inside, "", lease)
        return self.router(set_rule=set_rule)

    def test_router_that_forgets_the_label(self):
        router = self.forgetful()
        for renewals in (0, 2):
            opener = self.opener(router)
            opener.open()
            self.assertIn("opened", self.text())
            for _ in range(renewals):
                router.rules[PORT][3] = 1
                opener.renew()
                self.assertEqual(router.rules[PORT][3], 3600)
            opener.close()
            self.assertEqual(router.rules, {})
            self.assertIn("closed the port again", self.lines[-1])

    def test_rule_with_a_time_limit_is_replaced_when_it_ends(self):
        router = self.forgetful()
        router.set_rule(PORT, "127.0.0.1", PORT, "", 100)       # left by a crash
        opener = self.opener(router)
        self.assertEqual(opener.open(), 50)
        router.rules.clear()
        opener.renew()
        self.assertEqual(router.rules[PORT][3], 3600)
        opener.close()
        self.assertEqual(router.rules, {})

    def test_nothing_is_left_open_when_the_check_fails(self):
        def soap(router, head, body):
            if "GetSpecific" in head and router.rules:
                return router.fault(501)
            return FakeRouter.soap(router, head, body)
        router = self.router(soap=soap)
        opener = self.opener(router)
        self.assertEqual(opener.open(), ks.AGAIN_AFTER)
        self.assertEqual(router.rules, {})
        self.assertNotIn("may stay open", self.text())

    def test_nothing_is_left_open_without_an_answer(self):
        """The router adds the rule but its answer never comes."""
        def soap(router, head, body):
            answer = FakeRouter.soap(router, head, body)
            if "AddPortMapping" in head:
                time.sleep(0.8)
            return answer
        router = self.router(soap=soap)
        self.assertEqual(self.opener(router).open(), ks.AGAIN_AFTER)
        self.assertEqual(router.rules, {})

    def test_deletion_that_cannot_be_confirmed(self):
        def soap(router, head, body):
            if "Delete" in head:
                return router.fault(501)
            return FakeRouter.soap(router, head, body)
        opener = self.opener(self.router(soap=soap))
        opener.open()
        opener.close()
        self.assertIn("may stay open for up to an hour", self.lines[-1])

        def lying(router, port):
            pass                        # says yes and keeps the rule
        opener = self.opener(self.router(drop_rule=lying))
        opener.open()
        opener.close()
        self.assertIn("may stay open for up to an hour", self.lines[-1])

    def test_permanent_rule_is_deleted_and_refused(self):
        def set_rule(router, port, client, inside, label, lease):
            FakeRouter.set_rule(router, port, client, inside, label, 0)
        router = self.router(set_rule=set_rule)
        self.assertIsNone(self.opener(router).open())
        self.assertEqual(router.rules, {})
        self.assertIn("didn't open the port: it only makes permanent openings", self.text())

    def test_endless_pcp_and_pmp_leases_are_refused(self):
        def pcp(router, data):
            reply = bytearray(FakeRouter.pcp(router, data))
            if data[4:8] != bytes(4):
                reply[4:8] = b"\xff" * 4
            return bytes(reply)

        def pmp(router, data):
            reply = FakeRouter.pmp(router, data)
            return reply[:12] + b"\xff" * 4 if data[1] and data[8:12] != bytes(4) else reply
        for way, replaced in (("pcp", {"pcp": pcp}), ("pmp", {"pmp": pmp})):
            with type("Router", (FakeRouter,), replaced)((way,)) as router:
                self.lines.clear()
                self.assertIsNone(self.opener(router).open())
                self.assertEqual(router.rules, {})
                self.assertIn("permanent openings", self.text())

    def test_unreadable_answer_is_not_taken_for_a_no(self):
        with FakeRouter(("pcp",), twist="pmp short") as router:
            self.assertEqual(self.opener(router).open(), ks.AGAIN_AFTER)
            self.assertTrue(not router.rules or "may stay open" in self.text())

    def test_failed_renewal_and_then_the_end(self):
        router = self.router()
        opener = self.opener(router)
        opener.open()
        with mock.patch.object(router, "soap", lambda head, body: router.fault(501)):
            self.assertEqual(opener.renew(), ks.RETRY_AFTER)
        opener.close()
        self.assertEqual(router.rules, {})
        self.assertIn("closed the port again", self.lines[-1])

    def test_another_rule_in_place_of_ours_is_not_deleted(self):
        router = self.router()
        opener = self.opener(router)
        opener.open()
        FakeRouter.set_rule(router, PORT, "192.168.1.77", 5000, "xbox", 0)
        opener.renew()
        opener.close()
        self.assertEqual(router.rules, {PORT: ["192.168.1.77", 5000, "xbox", 0]})

    def test_stopping_while_it_opens(self):
        router = self.router()
        opener = self.opener(router)
        asked = []
        opener.ended = lambda seconds: asked.append(1) or len(asked) > 4
        self.assertIsNone(opener.open())
        opener.close()
        self.assertEqual(router.rules, {})
        self.assertNotIn("can't open ports by itself", self.text())

    def test_new_home_address(self):
        router = self.router()
        opener = self.opener(router)
        opener.open()
        places = [(None, "no network"), (("127.0.0.1", "127.0.0.9"), None)]
        opener.locate = lambda: places.pop(0)
        self.assertEqual(opener.renew(), ks.RETRY_AFTER)        # no network for a moment
        self.assertIn("No connection to the router", self.lines[-1])
        self.assertEqual(len(router.rules), 1)
        opened = []
        with mock.patch.object(ks.PortOpener, "open", lambda o: opened.append(o.place)):
            opener.renew()
        self.assertEqual(router.rules, {})                      # the old one is gone
        self.assertEqual(opened, [("127.0.0.1", "127.0.0.9")])
        self.assertIn("At home, enter this new address on the 3DS: 127.0.0.9", self.text())
        self.assertNotIn("127.0.0.9", ks.for_file("\n".join(self.lines)))

    def test_renewal_that_works_again(self):
        router = self.router()
        opener = self.opener(router)
        opener.open()
        said = len(self.lines)
        with mock.patch.object(router, "soap", lambda head, body: router.fault(501)):
            for _ in range(3):
                self.assertEqual(opener.renew(), ks.RETRY_AFTER)
        self.assertEqual(len(self.lines), said + 1)             # not a line every minute
        self.assertEqual(opener.renew(), 1800)
        self.assertIn("The port is open again", self.lines[-1])
        self.assertEqual(opener.renew(), 1800)
        self.assertEqual(len(self.lines), said + 2)
        opener.close()

    def test_helper_that_has_to_be_killed(self):
        helper = ks.HelperProcess.__new__(ks.HelperProcess)
        helper.partial = b""
        for code, killed in (("import time; time.sleep(60)", True),
                             ("import sys; sys.stdin.read()", False),
                             ("import os; os.kill(os.getpid(), 9)", True)):
            helper.process = subprocess.Popen([sys.executable, "-I", "-c", code],
                                              stdin=subprocess.PIPE, stdout=subprocess.PIPE)
            time.sleep(0.2)
            self.assertEqual(helper.stop(patience=1), [ks.MAY_STAY_OPEN] if killed else [])


class LateRouters(Case):
    """After a power cut the computer is often ready before the router is."""

    def attempts(self, opener, count):
        said = len(self.lines)
        for _ in range(count):
            self.assertEqual(opener.renew(), ks.AGAIN_AFTER)
        return len(self.lines) - said

    def opens(self, opener, router):
        said = len(self.lines)
        self.assertEqual(opener.renew(), 1800)
        self.assertEqual(len(router.rules), 1)
        self.assertIn("opened UDP port 27885", self.lines[said])
        self.assertIn("8.8.4.4", self.lines[said + 1])

    def test_router_that_is_not_ready_at_the_start(self):
        with FakeRouter(("upnp",)) as router:
            opener = self.opener(router)
            router.speaks = ()
            self.assertEqual(self.attempts(opener, 1), 3)
            self.assertIn("can't open ports by itself", self.lines[0])
            self.assertIn("by hand", self.lines[1])
            self.assertIn("again every 5 minutes", self.lines[2])
            self.assertEqual(self.attempts(opener, 3), 0)       # said once, not every time
            router.speaks = ("upnp",)
            self.opens(opener, router)
            opener.close()
            self.assertEqual(router.rules, {})

    def test_no_network_at_the_start(self):
        with FakeRouter(("upnp",)) as router:
            opener = self.opener(router)
            place, opener.place = opener.place, None
            now = [(None, "the network is not connected")]
            opener.locate = lambda: now[0]
            self.assertEqual(self.attempts(opener, 1), 3)
            self.assertIn("Can't open the port: the network is not connected", self.lines[0])
            self.assertEqual(self.attempts(opener, 3), 0)
            now[0] = (place, None)
            self.opens(opener, router)
            self.assertNotIn("this new address", self.text())
            opener.close()
            self.assertEqual(router.rules, {})

    def test_new_home_address_while_the_router_restarts(self):
        with FakeRouter(("upnp",)) as router:
            opener = self.opener(router)
            opener.open()
            place = opener.place
            opener.place = ("127.0.0.1", "127.0.0.9")           # it was opened for this one
            opener.locate = lambda: (place, None)
            router.rules.clear()
            router.speaks = ()
            self.attempts(opener, 1)
            self.assertEqual(self.text().count("At home, enter this new address on the 3DS: 127.0.0.1"), 1)
            self.assertEqual(self.attempts(opener, 3), 0)
            router.speaks = ("upnp",)
            self.opens(opener, router)
            opener.close()
            self.assertEqual(router.rules, {})

    def test_new_problem_is_said_and_so_is_an_old_one_that_returns(self):
        with FakeRouter(("upnp",)) as router:
            opener = self.opener(router)
            router.speaks = ()
            self.attempts(opener, 2)
            router.speaks = ("upnp",)
            router.set_rule(PORT, "192.168.1.77", 5000, "xbox", 0)
            self.assertEqual(self.attempts(opener, 2), 1)
            self.assertIn("didn't open the port: the port is already", self.lines[-1])
            router.rules.clear()
            self.opens(opener, router)
            opener.close()
            opener.method = None
            router.speaks = ()
            self.assertEqual(self.attempts(opener, 2), 3)

    def test_helper_goes_on_until_the_server_stops(self):
        """The whole loop of the second process, with a network that comes up late."""
        with FakeRouter(("upnp",)) as router:
            pauses, said = [], []
            place = ("127.0.0.1", "127.0.0.1")
            answers = [(None, "the network is not connected")] * 2 + [(place, None)] * 9
            kind = ks.PortOpener

            def opener(place, port, say, ended, locate):
                self.assertIsNone(place)
                return kind(place, port, said.append, router.pmp_port,
                            [("127.0.0.1", router.ssdp_port)], locate=locate)

            def wait(files, *rest):
                pauses.append(rest[-1])
                return [files if len(pauses) == 4 else []]
            with mock.patch.object(ks, "way_out", lambda bind: answers.pop(0)), \
                    mock.patch.object(ks, "PortOpener", opener), \
                    mock.patch.object(ks.signal, "signal"), \
                    mock.patch.object(ks, "select", mock.Mock(select=wait)):
                self.assertEqual(ks.port_helper(PORT, "0.0.0.0", None), 0)
            self.assertEqual(pauses, [300, 300, 1800, 1800])
            self.assertEqual([a[0] for a in router.actions].count("DeletePortMapping"), 1)
            self.assertEqual(router.rules, {})
            self.assertIn("closed the port again", said[-1])


class Routes(unittest.TestCase):
    def gateway(self, *routes):
        table = "Iface Destination Gateway Flags RefCnt Use Metric Mask MTU Window IRTT\n"
        table += "".join("%s 0 0 0\n" % r for r in routes)
        with mock.patch.object(ks.sys, "platform", "linux"), \
                mock.patch.object(builtins, "open", lambda *a: io.StringIO(table)):
            return ks.default_gateway()

    def test_linux(self):
        home = "eth0 00000000 0101A8C0 0003 0 0 100 00000000"
        wifi = "wlan0 00000000 0201A8C0 0003 0 0 600 00000000"
        lan = "eth0 0001A8C0 00000000 0001 0 0 100 00FFFFFF"
        half = "tun0 00000000 0100080A 0003 0 0 0 00000080"
        other_half = "wg0 00000080 00000000 0001 0 0 0 00000080"
        self.assertEqual(self.gateway(lan, wifi, home), "192.168.1.1")
        self.assertIsNone(self.gateway(half, other_half, home, lan))
        self.assertIsNone(self.gateway(home, other_half))
        self.assertIsNone(self.gateway(lan))
        quarter = "tun0 00000000 0100080A 0003 0 0 0 000000C0"
        self.assertEqual(self.gateway(quarter, home), "192.168.1.1")
        self.assertIsNone(self.gateway("eth0 junk"))

    def test_mac(self):
        ways = {"default": "192.168.1.1", "1.0.0.1": "192.168.1.1", "129.0.0.1": "192.168.1.1"}
        with mock.patch.object(ks.sys, "platform", "darwin"), \
                mock.patch.object(ks, "mac_gateway", lambda target: ways[target]):
            self.assertEqual(ks.default_gateway(), "192.168.1.1")
            ways["129.0.0.1"] = "10.8.0.1"
            self.assertIsNone(ks.default_gateway())

    def test_message(self):
        with mock.patch.object(ks, "default_gateway", lambda: None):
            self.assertIn("is a VPN on?", ks.way_out("0.0.0.0")[1])


class OutsideAddress(Case):
    def test_addresses(self):
        for ip, expected in (
                ("8.8.8.8", "enter this address: 8.8.8.8"),
                ("100.64.0.1", "shares one public address"), ("100.127.9.9", "CAN'T connect"),
                ("192.168.1.2", "Another router"), ("10.0.0.1", "CAN'T connect"),
                ("172.20.0.1", "CAN'T connect"), ("169.254.1.1", "CAN'T connect"), ("127.0.0.1", "CAN'T connect"),
                ("224.0.0.1", "CAN'T connect"), ("0.0.0.0", "didn't give"), ("", "didn't give"),
                (None, "didn't give"), ("1.2.3", "didn't give"), ("evil\nline", "didn't give")):
            with self.subTest(ip):
                self.assertIn(expected, ks.for_console("\n".join(ks.describe_outside(ip))))

    def test_gateway_must_be_a_home_router(self):
        for ip, home in (("192.168.0.1", True), ("10.1.1.1", True), ("172.31.0.1", True),
                         ("172.32.0.1", False), ("8.8.8.8", False), ("100.64.0.1", False)):
            self.assertEqual(ks.is_home_address(ip), home)

    def test_missing_address_still_opens(self):
        with FakeRouter(("upnp",), twist="no address") as router:
            self.assertTrue(self.opener(router).open())
        self.assertIn("didn't give its public address", self.text())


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
                self.assertEqual(opener.open(), None if twist == "permanent only"
                                 else ks.AGAIN_AFTER, twist)
                opener.close()
                self.assertLess(time.monotonic() - begin, 4, twist)
                self.assertIn(refused.get(twist, "can't open ports by itself"), "".join(lines), twist)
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
                self.assertEqual(self.opener(router, lines).open(), ks.AGAIN_AFTER, case)
                self.assertIn("can't open ports by itself", "".join(lines), case)
        at_once(check, (("pcp", "pcp wrong nonce"), ("pcp", "pmp short"), ("pmp", "pmp short"),
                        ("pmp", "pmp garbage"), ("pcp", "pmp wrong sender"),
                        ("pmp", "pmp wrong sender"), ("pmp", "zero lifetime")))

    def test_refusals_and_floods(self):
        for way in ("pcp", "pmp"):
            with FakeRouter((way,), twist="refuse") as router:
                self.lines.clear()
                self.assertEqual(self.opener(router).open(), ks.AGAIN_AFTER)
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

    def test_service_manager_that_signals_every_process(self):
        for way in ("pcp", "upnp"):
            with self.subTest(way), FakeRouter((way,)) as router:
                server = self.start(router)
                try:
                    self.wait_for(lambda: "8.8.4.4" in server.text(), "the address")
                    helper = subprocess.run(["pgrep", "-P", str(server.process.pid)],
                                            stdout=subprocess.PIPE).stdout.split()
                    self.assertEqual(len(helper), 1)
                    for number in (signal.SIGHUP, signal.SIGTERM):
                        os.kill(int(helper[0]), number)
                finally:
                    self.assertEqual(server.stop(signal.SIGTERM), 0)
                self.assertEqual(router.rules, {})
                self.assertIn("closed the port again", server.text())

    def test_failure_does_not_stop_the_server(self):
        def check(case):
            with FakeRouter(case[0], twist=case[1]) as router:
                server = self.start(router)
                try:
                    with udp_socket() as s:
                        s.settimeout(2)
                        s.sendto(hello(1), ("127.0.0.1", server.port))      # at once
                        self.assertEqual(s.recv(2048)[5], WELCOME)
                        self.wait_for(lambda: "by hand" in server.text(), "the result")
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
            self.wait_for(lambda: "Couldn't ask the router" in server.text(), "the message")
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
