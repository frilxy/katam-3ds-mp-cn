# Co-op server

One person runs this program while you play. It passes button presses between the 3DS
consoles. It does not contain the game and does not need a ROM.

You need one file, `katam_server.py`, and Python 3.8 or newer. Nothing else to install.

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

Computers can get a new address after a restart. If it stops working one day, compare step 1
with your router's rule. Many routers can reserve an address for a computer.

A server rented from a hosting company (a VPS) needs no port forwarding. Open UDP port 27885
in its firewall and use its public address.

## While you play

- The window shows who joins, leaves, or is refused and why.
- Player 1 starts the game. Nobody can join after that.
- For a new game, everyone leaves and joins again. The server does not need a restart.
- Press **Ctrl-C** to stop the server. This ends the game for everyone.

## If something is wrong

| What you see | What to do |
|---|---|
| "UDP port 27885 is already in use" | The server is already running in another window. |
| Nothing appears when a friend tries to join | Their packets do not arrive. Check the forwarding rule (UDP, not TCP), the firewall, and the address they typed. |
| It works at home but not from outside, and the rule is right | Compare the router's own internet address with your public one. If they differ, your provider shares one address between customers. Ask them for a public IPv4 address, or let someone else host. |
| "Refused: ... ROM" or "... build" | Everyone needs the same game version and the same build of the 3DS app. |
| "timed out" | That console lost its connection for 5 seconds. Its Kirby is now computer-controlled. |
| "DESYNC" | The consoles no longer agree on the game. Note the whole line and start a new game. |

## Options

    python3 katam_server.py --port 30000          use another UDP port
    python3 katam_server.py --bind 192.168.1.20   listen on one address only

Leave the port alone unless you have a reason to change it.

## Tests (for developers)

From the project folder:

    python3 -m unittest discover -s server/tests
