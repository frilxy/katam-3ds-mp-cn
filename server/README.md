# Co-op server

One person runs this program while you play. It passes button presses between the 3DS
consoles. It does not contain the game and does not need a ROM.

You need one file, `katam_server.py`, and Python 3.8 or newer. Nothing else to install.
`katam_check.py` is a second, optional file for testing the connection.

**Who should host?** Every button press travels through the server. Pick one of the players,
or someone roughly between you. Use a wired connection if you can.

## Start it on a Mac

1. Open **Terminal** (press Cmd-Space, type `Terminal`).
2. Type `cd ` with a space after it, drag the folder with `katam_server.py` into the window,
   and press Return.
3. Type this and press Return:

       caffeinate -i python3 katam_server.py

   `caffeinate -i` stops the Mac from falling asleep while you play. Keep the lid open.
4. If macOS asks whether Python may accept incoming connections, click **Allow**.

If macOS says `python3` needs the command line developer tools, that is Apple's own copy of
Python. Install it, or get Python from python.org.

## Start it on Linux

1. Copy `katam_server.py` to the computer.
2. In a terminal, go to its folder and run:

       python3 katam_server.py

3. If the computer has a firewall, open the port. With `ufw`:

       sudo ufw allow 27885/udp

   With `firewalld` (Fedora and similar), until the next restart:

       sudo firewall-cmd --add-port=27885/udp

A Linux desktop may suspend while you play. This prevents it on systems with systemd:

    systemd-inhibit --what=idle:sleep python3 katam_server.py

If that is refused, switch off automatic suspend in the power settings instead.

If you connect over SSH, start it inside `tmux` or `screen`. Otherwise the server stops when
the connection closes.

## Let friends in from outside your home

Only the host does this. The other players change nothing on their routers.

1. The server prints this computer's address when it starts, for example `192.168.1.20`.
2. Open your router's settings page and find **Port forwarding** (sometimes called "Virtual
   server" or "NAT").
3. Add a rule: protocol **UDP**, external port **27885**, internal port **27885**, to the
   address from step 1.
4. Find your public IP address. The router usually shows it on its status page. Send it to
   your friends. They type it on their 3DS.

Players in the host's own home type the address from step 1 instead.

### Or let the server ask the router

Some routers can open the port on request. Start the server like this:

    python3 katam_server.py --open-port

It prints one of these:

- **Opened**, with the address to give to your friends. The port is closed again when you stop the
  server. If the computer crashes, the router should close it by itself within an hour. A router
  that only makes permanent openings is not used.
- **Not supported**, or **refused**. Forward the port by hand as above. Many routers have a switch
  for this, with a name like "UPnP", "NAT-PMP" or "Allow automatic port sharing". On some it is
  set for each computer. The server keeps asking every 5 minutes, because after a power cut the
  router is often not ready yet. It says so when the port opens. Only a router that makes nothing
  but permanent openings is not asked again.
- **A warning** that friends still cannot connect, because your router has no public address of
  its own.

If the server cannot confirm that the port was closed, it says so. This can take up to 12 seconds
with a slow router.

The server talks only to your own router, opens only its own port, and never replaces a rule that
belongs to another device. Without `--open-port` it does not contact the router at all.

## Test it with your friend

Do this before you play. It needs no 3DS, and it does not take a player slot or disturb a game.

1. The host starts the server.
2. The friend copies `katam_check.py` to their computer (Mac or Linux), opens a terminal at home,
   types `cd ` and the folder with the file, and then runs it with the host's public address:

       python3 katam_check.py 203.0.113.7

3. After about 10 seconds it says whether the server can be reached, how long packets take, and how
   well the game should play. If it cannot be reached, it lists the likely causes in order.
4. The server's window shows "Connection check from ..." when the check arrives.

Run it from the friend's home, not from yours. Many routers do not let you reach your own public
address from inside. If you want to try alone, connect a laptop through your phone's mobile data.

Computers can get a new address after a restart. If it stops working one day, compare step 1
with your router's rule. Many routers can reserve an address for a computer.

A server rented from a hosting company (a VPS) needs no port forwarding. Open UDP port 27885
in its firewall and use its public address.

## While you play

- The window shows who joins, leaves, or is refused and why.
- **Check the names before Player 1 starts the game.** There is no password, so anyone who knows the
  address and has the same game can join. If you see a stranger, restart the server.
- Player 1 starts the game. Nobody can join after that.
- For a new game, everyone leaves and joins again. The server does not need a restart.
- Press **Ctrl-C** to stop the server. This ends the game for everyone, and their consoles are
  told so.

## If something is wrong

| What you see | What to do |
|---|---|
| "UDP port 27885 is already in use" | The server is already running in another window. |
| Nothing appears when a friend tries to join | Their packets do not arrive. Let them run `katam_check.py`. Check the forwarding rule (UDP, not TCP), the firewall, and the address they typed. |
| It works at home but not from outside, and the rule is right | Compare the router's own internet address with your public one. If they differ, your provider shares one address between customers. Ask them for a public IPv4 address, or let someone else host. |
| "Refused: ... ROM" or "... build" | Everyone needs the same game version and the same build of the 3DS app. |
| "timed out" | That console lost its connection for 5 seconds. Its Kirby is now computer-controlled. |
| "no progress with the save" | That console was still connected but stopped receiving or sending the save, so it was removed. If two or more players are left, the game starts without it. |
| "no new inputs" | That console was still connected but its game stood still for 15 seconds while the others waited for it. Its Kirby is now computer-controlled. |
| "messages not shown" | Too much happened at once, or the window was paused (Ctrl-S pauses it, Ctrl-Q continues). The game is not affected. |
| "DESYNC" | The consoles no longer agree on the game. Note the whole line and start a new game. |

## Options

    python3 katam_server.py --port 30000          use another UDP port
    python3 katam_server.py --bind 192.168.1.20   listen on one address only
    python3 katam_server.py --log server.log      also keep the messages in a file
    python3 katam_server.py --open-port           ask the router to open the port

Leave the port alone unless you have a reason to change it.

The log file is useful when something goes wrong. It holds the same messages with the date and
time, but no nametags and no IP addresses, so you can send it to someone. New messages are added
at the end. It never grows past 5 MB; the oldest ones are dropped.

## Tests (for developers)

From the project folder:

    python3 -m unittest discover -s server/tests
