# Playing online: letting the other player reach you

In an online versus match one player **hosts** and the other **joins**. The host's PC has to be reachable from the internet on one
**UDP port** (7777 unless you change it). The player who joins needs nothing special.

There are three ways to make the host reachable. Try them in this order.

## 1. UPnP (automatic)

With **Try UPnP** ticked, the game asks your router to forward the port to your PC, and removes the forwarding again when you stop
hosting or quit. Many home routers allow this out of the box. When it works, the Host panel shows your internet address: give that
and the port to the other player.

It fails when:

- **UPnP is off** on your router, or the router doesn't support it. Turn it on in the router's settings, or forward the port by hand
  (below).
- **The port is taken**: your router already forwards that UDP port to another device. Pick another port, or remove the old
  forwarding in the router's settings.
- **The router refuses**: some routers only allow forwardings set by hand. Forward the port by hand.
- **Double NAT or carrier-grade NAT** (below): UPnP can only talk to the router next to you, not to a second one in front of it.

## 2. Forwarding the port by hand

1. Find your PC's local address: open a command prompt and run `ipconfig`. Look for "IPv4 Address", for example `192.168.1.23`.
2. Open your router's settings page in a browser (often `192.168.1.1` or `192.168.0.1`; the address and login are usually on a
   sticker on the router).
3. Find "Port forwarding" (also called "Virtual server", "NAT" or "Applications").
4. Add a rule: protocol **UDP**, external port **7777**, internal port **7777**, internal address your PC's local address.
5. Save. Give the other player your internet address (search "what is my IP" in a browser) and the port.

It helps to give your PC a fixed local address in the router (often called "DHCP reservation"), so the rule keeps pointing at it.

## Double NAT and carrier-grade NAT

If the game says your router's internet address is a **private** one (it starts with `10.`, `172.16.` to `172.31.` or `192.168.`),
there is a second router in front of yours, for example your provider's modem and your own Wi-Fi router. Forward the port on the
outer one too (to your router's address), or put the modem in "bridge mode", or use a VPN.

If the address starts with **`100.64.` to `100.127.`**, your provider shares one internet address among many customers
(**carrier-grade NAT**, common on mobile and some fibre connections). No forwarding can reach you then. Use a VPN, or ask your
provider for a public address (some offer it on request).

## 3. A VPN (works almost everywhere)

A gaming VPN puts both PCs on one private network, so no forwarding is needed at all. Free choices:
[Tailscale](https://tailscale.com), [ZeroTier](https://www.zerotier.com) and [Radmin VPN](https://www.radmin-vpn.com).

1. Both players install the same VPN and join the same network (Tailscale: invite the other player to your tailnet or share the
   machine; ZeroTier: both join one network ID; Radmin VPN: one creates a network, the other joins it with its name and password).
2. The host leaves **Try UPnP** unticked and hosts as usual.
3. The host gives the other player their **VPN address** (shown in the VPN program, for example `100.101.102.103` for Tailscale or
   `26.x.x.x` for Radmin VPN) and the port.

## The Windows firewall prompt

The first time you host, Windows asks whether the game may communicate on networks. Allow it on **private networks** (and on public
networks only if you host from one). If you clicked Cancel by mistake, open "Allow an app through Windows Firewall" in the Start menu
and tick the game there.

## Still not working?

- Check that both of you use the same port and that the host typed nothing else into the address.
- Some routers need a restart after a new forwarding.
- Security software other than the Windows firewall can block the game too.
