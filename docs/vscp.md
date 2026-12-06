# What is VSCP

**VSCP**, the *Very Simple Control Protocol*, is a free and open protocol for
automation, IoT and machine-to-machine communication, used for home and
building automation, sensors and control. VSCP is
placed in the public domain: anyone can use it, change it and build products
with it.

The idea is simple: **devices tell each other what happens, as events.** A
thermometer says "it is 21.5 °C". A button says "I was pressed". A
controller says "turn off zone 1". Every device on the network can see
these events, and each device decides on its own what to do with them.

## Events

Everything in VSCP is an event. An event has a few fixed parts:

[![Anatomy of a VSCP event](images/vscp-event.svg)](images/vscp-event.svg)

| Part | Meaning |
| ---- | ------- |
| **Class** | The kind of event: measurement, alarm, control, information, … |
| **Type** | What happened within the class. In CLASS1.ALARM, type 2 is *Alarm occurred* and type 13 is *Alarm reset* |
| **GUID** | A 16-byte globally unique id of the sender |
| **Data** | Details: the measured value, the alarm number, the zone the event is for, … |
| **Priority**, **time** | How urgent the event is, and when it happened |

Classes and types are defined in the
[VSCP specification](https://docs.vscp.org/spec/latest/#/), so a device from
one maker understands events from another. This node is mostly a
*receiver*: it shows what other devices send.

| Class | Types | What the display does |
| ----- | ----- | --------------------- |
| CLASS1.MEASUREMENT (10), CLASS2.MEASUREMENT_STR (1040) and the other measurement classes | All | A [variable](templates.md#variables) keeps the value and unit, shown with `{{name}}` |
| Any class | Any | A variable can show any part of any event: a data byte, a number in the data, the type as text … |
| CLASS1.ALARM (1) | 2 Alarm occurred, 13 Alarm reset | Starts and clears the [alarms](templates.md#alarms) of the layout: the display blinks |
| CLASS1.DISPLAY (102) | 1–6, 32, 48, 49 | Text, buffer parameters, backlight and colour. See [VSCP node](vscp-node.md#events-the-node-understands) |
| CLASS1.INFORMATION (20) | 1 Button | *Sent* when the button is clicked |
| CLASS1.PROTOCOL / CLASS2.PROTOCOL | Register read/write | Configuration with [registers](vscp-node.md#registers) and the [MDF](vscp-node.md#mdf) |

### Level I and Level II

VSCP has two levels:

- **Level I** events carry at most 8 data bytes and use classes 0–511. They
  fit in one CAN frame, so the same events work on small CAN and RS-485
  nodes.
- **Level II** events carry up to 512 data bytes and use classes up to
  65535. They are for TCP/IP networks. Class 1040 is a Level II class that
  sends a measurement as text, for example `"21.5"`. The display understands
  both.

Level I events can travel over Level II networks unchanged, so a small CAN
sensor behind a gateway can show its readings on this display.

## GUID, zone and subzone

The **GUID** says *who* sent the event. Each VSCP device has its own GUID.
This node makes its GUID from its WiFi MAC address:
`FF:FF:FF:FF:FF:FF:FF:FE:` + the six MAC bytes + `00:00`. A
[variable](templates.md#variables) can listen to a single sender by its GUID.

**Zone** and **subzone** say *what* an event is about, as numbers you choose:
zone 1 can be "the house" and subzone 2 "the kitchen". Many events carry
them in their data. A receiver is set up to act on certain zones and
subzones. The value **255 means "all"**.

## How devices act on events

VSCP devices don't call each other. A sender doesn't know who is listening,
and a receiver doesn't need to know who sends. Instead, a receiving device
has a **decision matrix**: a short list of rules, each saying *"when an event
with this class, type, zone and subzone arrives, do this"*.

| When this event arrives | Do this |
| ----------------------- | ------- |
| CLASS1.INFORMATION, Button, zone 1 | Show the next screen |
| CLASS1.CONTROL, TurnOff, zone 1 | Turn the display off |
| CLASS1.ALARM, Alarm occurred, from GUID …:00:17 | Turn on the warning lamp |

So adding a new device needs no change on the senders. A relay node, a
dashboard and a logger can all react to the same event, each in its own way.
See [Templates](templates.md) for how events become text on the display.

## Transports

The event is the same on every network. VSCP defines how events travel over
CAN, RS-485, TCP/IP, UDP, multicast, MQTT, websockets and more. This node
takes events from every transport you enable, and sends its own events on
all of them:

| Transport | Typical use |
| --------- | ----------- |
| VSCP link protocol (TCP 9598) | The [VSCP daemon](https://github.com/grodansparadis/vscp) or VSCP Works connects to the node and sends it events, or the node connects to the daemon with the [link client](transports.md#vscp-link-client) and receives them |
| MQTT | The node subscribes to a topic: anything that publishes VSCP events there (Home Assistant, Node-RED, other nodes) reaches the display |
| Multicast | Every VSCP device on the local network sends to all at once, with no server. The display sees every sensor that uses it |
| UDP, websockets | Your own programs and web pages |

The transports are described under [Transports](transports.md).

## Tools and more information

- [VSCP site](https://www.vscp.org)
- [VSCP documentation](https://docs.vscp.org/), including the
  [specification](https://docs.vscp.org/spec/latest/#/) with all classes
  and types
- [VSCP daemon](https://github.com/grodansparadis/vscp): a server that
  collects events from many devices and transports, and acts on them
- VSCP Works: a desktop tool to watch events, send events and configure
  devices

[filename](./bottom-copyright.md ':include')
