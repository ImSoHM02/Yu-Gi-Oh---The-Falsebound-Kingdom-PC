#!/usr/bin/env python3
"""A mock UPnP router (Internet Gateway Device) on 127.0.0.1 for the tests of the port's router port mapping (docs/upnp.md): by hand,
and by tools/checks/vs_online_test.py's case upnp (the Host panel's Try UPnP through the --vs-auto hooks).

  python upnp_mock.py [--port 0] [--ext-ip 203.0.113.7] [--refuse-leases] [--taken-by 192.168.1.50]
                      [--strict-overwrite] [--add-conflict] [--desc-delay-ms N] [--add-delay-ms N]

Prints the device-description URL; run the game with PORT_UPNP_IGD_URL=<that URL>. Serves the root description and the four SOAP
actions port_upnp.c uses (GetExternalIPAddress, GetSpecificPortMappingEntry, AddPortMapping, DeletePortMapping) and logs each one.
Binds 127.0.0.1 only (no firewall prompt, nothing reachable from outside), no SSDP. The same behaviours as the C mock of the self
test (src/port_upnp_selftest.c).
"""
import argparse
import re
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

SVC = "urn:schemas-upnp-org:service:WANIPConnection:1"
ROOT = f"""<?xml version="1.0"?>
<root xmlns="urn:schemas-upnp-org:device-1-0"><specVersion><major>1</major><minor>0</minor></specVersion>
<device><deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType><friendlyName>Mock router</friendlyName>
<UDN>uuid:00000000-0000-0000-0000-000000000001</UDN><deviceList><device>
<deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType><UDN>uuid:00000000-0000-0000-0000-000000000002</UDN>
<serviceList><service><serviceType>urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1</serviceType>
<serviceId>urn:upnp-org:serviceId:WANCommonIFC1</serviceId><SCPDURL>/WANCfg.xml</SCPDURL><controlURL>/ctl/CmnIfCfg</controlURL>
<eventSubURL>/evt/CmnIfCfg</eventSubURL></service></serviceList><deviceList><device>
<deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType><UDN>uuid:00000000-0000-0000-0000-000000000003</UDN>
<serviceList><service><serviceType>{SVC}</serviceType><serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId>
<SCPDURL>/WANIPCn.xml</SCPDURL><controlURL>/ctl/IPConn</controlURL><eventSubURL>/evt/IPConn</eventSubURL></service></serviceList>
</device></deviceList></device></deviceList></device></root>
"""
ENV = ('<?xml version="1.0"?>\r\n<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
       's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>{}</s:Body></s:Envelope>\r\n')

lock = threading.Lock()
maps = {}  # external port -> (client, desc, lease)
args = None


def arg(body, name):
    m = re.search(rf"<{name}>([^<]*)</{name}>", body)
    return m.group(1) if m else ""


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *a):
        pass

    def send(self, status, body, ctype='text/xml; charset="utf-8"'):
        data = body.encode()
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)
        self.close_connection = True

    def ok(self, action, inner=""):
        self.send(200, ENV.format(f'<u:{action}Response xmlns:u="{SVC}">{inner}</u:{action}Response>'))

    def fault(self, code, text):
        print(f"  -> error {code} {text}", flush=True)
        self.send(500, ENV.format('<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>'
                                  f'<UPnPError xmlns="urn:schemas-upnp-org:control-1-0"><errorCode>{code}</errorCode>'
                                  f'<errorDescription>{text}</errorDescription></UPnPError></detail></s:Fault>'))

    def do_GET(self):
        print(f"GET {self.path}", flush=True)
        time.sleep(args.desc_delay_ms / 1000)
        if self.path == "/rootDesc.xml":
            self.send(200, ROOT, "text/xml")
        else:
            self.send(404, "not found", "text/plain")

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode(errors="replace")
        action = (self.headers.get("SOAPAction", "").strip('"').split("#") + [""])[1]
        port = arg(body, "NewExternalPort")
        print(f"POST {self.path} {action} port={port}", flush=True)
        if self.path != "/ctl/IPConn":
            return self.fault(401, "Invalid Action")
        if action == "GetExternalIPAddress":
            return self.ok(action, f"<NewExternalIPAddress>{args.ext_ip}</NewExternalIPAddress>")
        if action == "GetSpecificPortMappingEntry":
            with lock:
                m = maps.get(port)
            if m is None:
                return self.fault(714, "NoSuchEntryInArray")
            return self.ok(action, f"<NewInternalPort>{port}</NewInternalPort><NewInternalClient>{m[0]}</NewInternalClient>"
                                   f"<NewEnabled>1</NewEnabled><NewPortMappingDescription>{m[1]}</NewPortMappingDescription>"
                                   f"<NewLeaseDuration>{m[2]}</NewLeaseDuration>")
        if action == "AddPortMapping":
            client, desc, lease = arg(body, "NewInternalClient"), arg(body, "NewPortMappingDescription"), arg(body, "NewLeaseDuration")
            err = 0
            with lock:
                if args.add_conflict:
                    err = 718
                elif args.refuse_leases and lease not in ("", "0"):
                    err = 725
                elif port in maps and (args.strict_overwrite or maps[port][0] != client):
                    err = 718
                else:
                    maps[port] = (client, desc, lease)
                    print(f"  mapped UDP {port} -> {client} lease {lease} '{desc}'", flush=True)
            time.sleep(args.add_delay_ms / 1000)
            if err == 718:
                return self.fault(718, "ConflictInMappingEntry")
            if err == 725:
                return self.fault(725, "OnlyPermanentLeasesSupported")
            return self.ok(action)
        if action == "DeletePortMapping":
            with lock:
                m = maps.pop(port, None)
            if m is None:
                return self.fault(714, "NoSuchEntryInArray")
            print(f"  removed UDP {port}", flush=True)
            return self.ok(action)
        return self.fault(401, "Invalid Action")


def main():
    global args
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=0, help="TCP port on 127.0.0.1 (0 = the system picks)")
    ap.add_argument("--ext-ip", default="203.0.113.7", help="the router's internet address (192.168.x.x = double NAT, 100.64.x.x = CGNAT)")
    ap.add_argument("--refuse-leases", action="store_true", help="AddPortMapping with a lease answers 725")
    ap.add_argument("--taken-by", default=None, help="the game's port is already forwarded to this address (with --game-port)")
    ap.add_argument("--game-port", default="7777", help="the port --taken-by applies to")
    ap.add_argument("--strict-overwrite", action="store_true", help="an add over any existing entry answers 718")
    ap.add_argument("--add-conflict", action="store_true", help="every add answers 718")
    ap.add_argument("--desc-delay-ms", type=int, default=0, help="answer the device description this late")
    ap.add_argument("--add-delay-ms", type=int, default=0, help="apply AddPortMapping at once, answer it this late")
    args = ap.parse_args()
    if args.taken_by:
        maps[args.game_port] = (args.taken_by, "another device", "0")
    srv = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print(f"PORT_UPNP_IGD_URL=http://127.0.0.1:{srv.server_address[1]}/rootDesc.xml", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
