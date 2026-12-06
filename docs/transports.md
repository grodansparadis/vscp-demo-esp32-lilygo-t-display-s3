# Transports

The display takes events from every transport that is on, and sends its own
events (the button, heartbeats, register answers) on all of them. Events
that arrive are given to the display and the [node](vscp-node.md); they are
not passed on to the other transports.

| Transport | Default | Port | Use |
| --------- | ------- | ---- | --- |
| [VSCP link server](#vscp-link-server) | On | TCP 9598 | Tools and the VSCP daemon connect and send events |
| [VSCP link client](#vscp-link-client) | Off | TCP 9598 | The node connects to a VSCP server and gets its events |
| [MQTT](#mqtt) | Off | 1883 | Events from an MQTT broker |
| [Multicast](#multicast) | Off | UDP 9598, `224.0.23.158` | Events from all VSCP nodes on the local network |
| [UDP](#udp) | Off | UDP 33333 | Events sent to the node |
| [Websockets](#websockets) | Off | TCP 8884 | `/ws1` (text) and `/ws2` (JSON), for web pages |

## VSCP link server

The [tcp/ip link protocol](https://docs.vscp.org/spec/latest/#/./vscp_tcpip):
connect to port 9598, log in and send events. The default login is `vscp` /
`secret` (**Configuration → VSCP Link Srv**). TLS can be turned on.

```
user vscp
pass secret
send 0,10,6,0,,0,-,0x88,0x82,0x08,0x66
```

The VSCP daemon, VSCP Works and your own programs use it. `retr` and
`chkdata` give the events the node sends (for example register answers).

## VSCP link client

The node connects to a VSCP server (the
[VSCP daemon](https://github.com/grodansparadis/vscp)), logs in and sends it
its events. With **Receive events from the server** on, it also asks the
server for waiting events every second (`retr 16`) and **shows them**. This
is the easiest way to show everything your VSCP system does, when the
daemon collects events from CAN, other networks and MQTT.

| Setting | Default | Description |
| ------- | ------- | ----------- |
| Enable | off | Connect to the server |
| Server, port | , 9598 | Host name or IPv4 address of the server |
| Username, password | `admin` / `secret` | Empty user for a server without login |
| Receive events from the server | off | Get the server's events and show them |

If the connection breaks the client connects again after 5 s, doubling the
wait up to a minute. The page shows the state, counters and the last
problem.

## MQTT

The node subscribes to the **subscribe topic** and shows the VSCP events
published there. It publishes its own events on the **publish topic**.

| Setting | Default |
| ------- | ------- |
| Broker | `mqtt://`, port 1883, optional user name and password |
| TLS | Off. CA certificate, client certificate and key (PEM) can be set |
| Publish topic | `vscp/{{guid}}/{{class}}/{{type}}/{{sindex}}` |
| Subscribe topic | `vscp/#`: every event published by VSCP nodes with the default topic |
| Payload format | JSON (also XML, VSCP string or binary frame) |

Narrow the subscribe topic to what the display needs, for example
`vscp/+/10/#` for CLASS1.MEASUREMENT only, or
`vscp/FF:FF:FF:FF:FF:FF:FF:FE:60:55:F9:AB:CD:EF:00:00/#` for one node.
Topics can contain `{{guid}}`, `{{node}}` and `{{nickname}}`.

## Multicast

[VSCP multicast](https://docs.vscp.org/spec/latest/#/./vscp_over_multicast)
on group `224.0.23.158`, port 9598. Every VSCP node on the network that
sends multicast reaches the display, with no server. Frames are encrypted
with the node's security key (AES, **Configuration → Module**) by default:
all nodes need the same key.

## UDP

VSCP UDP frames on port 33333; receive and send are switched on separately.
Encrypted with the security key by default.

## Websockets

The VSCP websocket protocols `/ws1` and `/ws2` on port 8884 (or on the web
server's port), with the login `vscp` / `secret`. A web page can send events
to the display and see the events it sends.

[filename](./bottom-copyright.md ':include')
