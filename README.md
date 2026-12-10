## About this fork

This fork is MeshCore `repeater-v1.19.0` (commit `a2921870`) with changes to the repeater (`examples/simple_repeater`)
only. The Companion, the Room Server, the radio code and the protocol are unchanged, and `ver` still prints
`v1.19.0 (Build: 3 Dec 2026)`, the same text as stock. A repeater of this fork talks to stock repeaters like any other
stock node: no packet type, field or frame is added.

### What differs from stock

| Change | What it does |
|---|---|
| Channel filter | A repeater does not forward flood packets of hashtag channels on a list of up to 16, or forwards them only up to a hop limit. |
| Hop filter | A repeater drops flood packets that a rule on a list of up to 8 hits. A rule is one repeater or two repeaters in a row, anchored at the end, at the start or anywhere in the path of the packet. Meant for repeaters that feed floods from another area into the local mesh. |
| Path1 filter | A repeater does not forward flood packets with 1 byte path hashes, but still processes them itself. Off at the factory. |
| `flood.max.type` | A hop limit per packet type, next to the stock `flood.max`, `flood.max.unscoped` and `flood.max.advert`. |
| Factory values | `flood.max.type` starts with `req`, `response` and `anonreq` at 5 hops, the channel filter starts on with a list of 6 channels, the hop filter starts on with an empty list, the path1 filter starts off. |
| RX power saving (RXPS) | `set radio.rxps` lets an SX1262 or LR1110 radio sleep between short receive windows. Off at the factory, not available on STM32WL boards (Wio-E5 mini, Nucleo WL55). |
| Strict setters | `set` commands for numbers and on/off (among others `tx`, `lat`, `lon`, `flood.max`, `flood.max.unscoped`, `flood.max.advert`, `flood.advert.interval`, `advert.interval`, `int.thresh`, `agc.reset.interval`, `path.hash.mode`, `multi.acks`, `repeat`, `cad`, `allow.read.only`, `powersaving`) take what stock takes with the same meaning (`set tx 20.0`, `set repeat ON`, `set agc.reset.interval 5000` is 1020, `powersaving status`) and answer an error, storing nothing, for text that is not a number, an overflow, a value outside the range of the setting and input that stock read differently from what was typed (`set tx 20.5` was 20, `set lat 53,5` was 53, `set cad ON` was off). The stock commands take garbage as 0. |
| Robustness fixes | The nRF52 USB serial port no longer stalls the main loop with no terminal attached. The nRF52 clock and uptime do not jump when the 32-bit `millis()` wraps after 48.5 days. The nRF52 signature check refuses an all-zero key before the CC310 sees it. SX126x boards wake the chip before the AGC reset, and the AGC lockup register (0x8B5) is set on every SX1262 board and survives the radio sleep. **Difference from stock:** stock sets this register only on the boards that define the patch (Heltec V4 and a few others). This fork sets it on all SX1262 boards, also with RXPS off. Its effect on boards without the Heltec front end is not measured. |
| CC310 fix | The workaround of [meshcore-dev/MeshCore PR 3849](https://github.com/meshcore-dev/MeshCore/pull/3849) (commit `7d9508c1`, cherry-picked from `ab7b5d87`): on nRF52 boards with the CC310 crypto unit, a mutex can stay locked after a failed signature check. `src/Identity.cpp` unlocks it. Stock 1.19.0 has this fix as well (merged with the 1.19.0 update). |

Everything else behaves as in stock 1.19.0, including every other default value. RXPS and the stricter number checks are the exceptions that change how a command behaves, see the next sections.

### Factory values, stock against this fork

Only values that differ are listed. All other stock values stay.

| Setting | Stock 1.19.0 | This fork |
|---|---|---|
| `flood.max.type` (pref `f_max_pt`) | command does not exist | `req:5 response:5 anonreq:5` (stored as `0:5,1:5,7:5`) |
| Channel filter (`set filter`, file `/chfilter`) | does not exist | on; `#wardriving` not forwarded, `#bots`, `#bot`, `#wetter`, `#test`, `#ping` forwarded up to 3 hops |
| Hop filter (file `/hopfilter`) | does not exist | on, list empty (drops nothing) |
| Path1 filter (file `/pathfilter`) | does not exist | off |
| RXPS (`radio.rxps`) | command does not exist | off |

### Updating an existing repeater

A repeater that runs stock 1.19.0 (or 1.18.0) and gets this firmware keeps its own settings and gains the factory values above:

* The stock `/prefs.json` has no key `f_max_pt`, so the factory limits `0:5,1:5,7:5` apply. Name, radio, `flood.max`,
  `flood.max.unscoped`, `flood.max.advert`, `tx` and every other stored value stay as they are.
* There is no `/chfilter`, `/hopfilter` or `/pathfilter` yet, so the channel filter starts with its factory list, the hop
  filter starts empty and the path1 filter starts off. The files are written with the first change of a list or of a switch.
* The stock `/prefs.json` has no `rxps_*` keys either, so RXPS stays off. The update never switches it on and moves no other value.
* Exception: a `/prefs.json` that already has the key `f_max_pt` keeps it, also when it is empty (`set flood.max.type <type> off`
  for every type leaves an empty list, and it stays empty).

A repeater that runs an earlier build of this fork (based on 1.18.0) keeps its filter files: `/chfilter` with up to 8
entries and `/hopfilter` with rules of the old format (one repeater, no anchor, read as `end` rules) load unchanged, and the
factory list change (`#bot` added) only applies to a node that has no `/chfilter` yet.

The host test `test/test_update_defaults` runs this boot sequence on a stock 1.18.0 prefs file, and the file tests of
`test/test_channel_filter` and `test/test_hop_filter` load files of the 1.18.0 based builds. The update from stock 1.18.0 was
checked on hardware with the 1.18.0 based build on a Heltec V3 (stock 1.18.0 with `flood.max` 20, `flood.max.advert` 9
and a changed name, then the fork flashed over it: `get flood.max` printed `> 20`, `get name` the changed name, `get radio`
and `get tx` the old values). The update from the 1.18.0 based build to the 1.19.0 based build was checked on a RAK4631
(4 Dec 2026): `ver` printed `v1.19.0`, `get radio` and `get tx` the old values, a `/hopfilter` with a rule of the old
format and the saved channel list loaded unchanged, and new hop rules and `filter path1 on` were still set after a reboot.

```
> get flood.max.type
> req:5 response:5 anonreq:5
> get filter
filter on, 6 of 16 entries, factory list; hop filter on, 0 of 8 entries; path1 off
```

### Going back to stock

Flashing stock over this firmware works without erasing anything. Stock does not know the files `/chfilter`, `/hopfilter`
and `/pathfilter` (no code in stock opens them), so they stay on the flash unread. Stock reads `/prefs.json` with the key
`f_max_pt` in it and skips the key. Checked on a Heltec V3 with stock 1.18.0 flashed over the 1.18.0 based build: `ver`,
`get name`, `get flood.max`, `get flood.max.advert`, `get radio` and `get tx` printed the values that were set, and
`get filter` printed `??: filter`. The same holds for the `rxps_*` keys that are written at the end of the `radio` object: stock skips them (host test `test/test_rxps_prefs`, `WayBackToStockIgnoresTheRxpsKeysAndKeepsTheRest`; not tried with the stock firmware on a board). The `erase` command removes the files with the rest of the file system.

Going back to an earlier build of this fork that holds only 8 channels is different: a `/chfilter` with more than 8
entries is a damaged file for that build, so its channel filter starts off (the repeater starts anyway), and a
`/hopfilter` with an anchor or a run of two repeaters switches its hop filter off the same way. `set filter on` repairs both.

### New commands

The full description is in [docs/cli_commands.md](docs/cli_commands.md). The commands work on the serial console and in
the remote admin CLI. All replies fit one CLI reply (at most 150 characters).

**`set flood.max.type <type> <hops|off>`** and **`get flood.max.type`**

`type` is a name or a number 0 to 15: `req` 0, `response` 1, `txt` 2, `ack` 3, `advert` 4, `grptxt` 5, `grpdata` 6,
`anonreq` 7, `path` 8, `trace` 9, `multipart` 10, `control` 11, `raw` 15. `hops` is 0 to 64, `off` removes the limit of that
type. The strictest of all applying limits wins (`flood.max`, `flood.max.unscoped`, `flood.max.advert`, this one).

```
> get flood.max.type
> req:5 response:5 anonreq:5
> set flood.max.type grpdata 4
OK
```

**`set radio.rxps <mode>`** and **`get radio.rxps`**

RX power saving puts the radio to sleep between short receive windows. A packet is still caught when its preamble is long
enough for the windows, so a node that listens like this can miss a packet that a node with continuous receive hears. It is off at the factory.
Only the guarded levels 1 to 8 exist, and manual periods are accepted only inside the datasheet timing. Boards with an
SX1262 or an LR1110 have it, boards with an SX1276 do not and STM32WL boards (Wio-E5 mini, Nucleo WL55) are built without it
(the command is not found there). `mode` is `off`, `on`, `conservative`, `balanced`, `max`, `level <1-8> [preamble 16|32]` or
`<rx_us> <sleep_us>`. The setting is saved and applied at once. It is described in
[docs/cli_commands.md](docs/cli_commands.md#rx-power-saving-rxps).

```
> set radio.rxps balanced
OK - on,level=6,preamble=16,rx=25313,sleep=11882
> get radio.rxps
> desired=on,effective=armed,supported=yes,err=0,fail=0,level=6,catch=10.2,preamble=16,rx=25313,sleep=11882
```

**`filter channel add <#name> [hops <N>]`**, **`filter channel del <#name>`**, **`filter channel list [page]`**

`#name` is the hashtag channel with the `#`, up to 31 characters, no spaces. Without `hops` the channel is not forwarded;
with `hops N` (1 to 64) it is forwarded while the packet has made fewer than `N` hops. The public channel is refused.
The channel is recognised by its hash byte and the 2 byte MAC with the key `SHA256("#name")[:16]`; nothing is decrypted.

```
> filter channel list
1/1
1 #wardriving 81 drop 0/0
2 #bots 44 hops3 0/0
3 #bot ca hops3 0/0
4 #wetter 62 hops3 0/0
5 #test d9 hops3 0/0
6 #ping 28 hops3 0/0
> filter channel add #claudetest hops 2
OK #claudetest hash 2d fp 70 hops2
> filter channel del #claudetest
OK deleted #claudetest
```

A list line is: number, name, channel hash, rule, packets seen / packets dropped.

**`filter hop add [start|end|path] <hexA>[,<hexB>]`**, **`filter hop del [start|end|path] <hexA>[,<hexB>]`**, **`filter hop list [page]`**

A rule is one repeater `A`, or two repeaters `A,B` in a row (`A` nearer to the sender), and an anchor: `end` (the default:
the last path entry is `A`, or the last two are `A,B`), `start` (the first entry is `A`, or the first two are `A,B`) or
`path` (`A,B` directly behind each other anywhere in the path, two repeaters only). Each repeater is 6 to 64 hex characters
(an even number): a whole public key or its first 3 bytes or more; only the first 3 bytes are kept. Two repeaters are
joined by a comma without a blank. `del` takes 2 to 64 characters per repeater; a short prefix works when exactly one rule
matches, with the same anchor and number of repeaters. A flood packet is dropped when a rule hits its path; only the first
1, 2 or 3 bytes of each prefix are compared, the sender of the packet chooses the path hash size. Direct packets and
packets with no path entry are never filtered. Refused: fewer than 6 characters, not hex, the repeater's own key, both
repeaters the same, `path` with one repeater, a duplicate, a full list. When another repeater this node has heard starts
with the same first byte as `A` or `B`, `add` stores the rule and adds a warning.

The last path entry is written by the neighbour that passed the packet on, so `end` with one repeater cannot be dodged by a
sender. The earlier entries can be preset by the sender, so `start` and `path` rules can be dodged (details in
[docs/hop_filter.md](docs/hop_filter.md)).

```
> filter hop add 0102030405060708
OK 010203 blocked, no. 1
> filter hop add path aabbcc,112233
OK path:aabbcc,112233 blocked, no. 2
> filter hop list
1/1
1 010203 0/0/0
2 path:aabbcc,112233 0/0/0
> filter hop add e026c4
Err - that is this repeater's own key
> filter hop del 01
OK deleted 010203
```

A list line is: number, rule, packets dropped with a 1 byte / 2 byte / 3 byte path hash. A rule of the anchor `end` with one
repeater is shown as the bare prefix, any other as `anchor:A[,B]`. The warning reads
`OK aabbcc blocked, no. 1, Warn - 1 other neighbour(s) share the first byte aa, e.g. aa1122` (seen in the host test, not yet
on a node that had such a neighbour).

**`filter path1 [on|off]`**

Switches the path1 filter. On, the repeater does not forward a flood packet with 1 byte path hashes, at any hop count, also
one heard straight from its sender. It still processes the packet itself (adverts are learned, logins and requests to it are
answered, ACKs and path replies arrive) and marks it as seen. Direct packets are not touched. It only acts while the main
switch is on. Without a value the command prints the state and how many packets were not forwarded since the start. See
[docs/path1_filter.md](docs/path1_filter.md).

```
> filter path1
path1 filter off, 0 not forwarded
> filter path1 on
OK path1 filter on
```

**`set filter on|off`** and **`get filter`**

The main switch. It is one switch for the channel filter and the hop filter, and the path1 filter only acts while it is on
(the path1 filter keeps its own switch, `set filter on` never switches it on). `get filter` prints the state of all three.
`clear stats` resets the counters of all lists.

```
> get filter
filter on, 6 of 16 entries, factory list; hop filter on, 2 of 8 entries; path1 off
> set filter off
OK filter off
```

### Files, limits, costs

| File | Content | Size |
|---|---|---|
| `/prefs.json` | stock prefs file, one added key `f_max_pt` | as stock |
| `/chfilter` | channel list and switch, CRC-32 | at most 828 bytes |
| `/hopfilter` | hop rules and switch, CRC-32 | at most 76 bytes |
| `/pathfilter` | path1 switch, CRC-32 | 12 bytes |

The filter files are written through a temporary file on nRF52 and STM32 (written, checked, renamed) and directly on
ESP32 and RP2040, the way `/prefs.json` is written there. A file that is damaged (length, magic, version, CRC, content)
switches that filter off and is left as it is; the repeater starts anyway. `get filter` names the fault, and
`set filter on` replaces the file with the factory list (channel filter) or an empty list (hop filter); `filter path1 on`
replaces the path1 file.

Limits: 16 channels, 8 hop rules, channel names up to 31 characters, hops 1 to 64.

Build size against stock 1.19.0 (`pio run -e <env>`, same toolchain, bytes from the PlatformIO report; stock is the tag
`repeater-v1.19.0`, so both sides contain the CC310 fix):

| Environment | Flash stock | Flash fork | Difference | RAM stock | RAM fork | Difference |
|---|---|---|---|---|---|---|
| `RAK_4631_repeater` | 477624 | 501728 | +24104 | 37944 | 39224 | +1280 |
| `Heltec_v3_repeater` | 1187373 | 1202677 | +15304 | 63032 | 64240 | +1208 |
| `wio-e5-mini_repeater` | 209420 | 222716 | +13296 | 17524 | 18732 | +1208 |
| `Xiao_rp2040_repeater` | 274728 | 287136 | +12408 | 25184 | 26392 | +1208 |

The `wio-e5-mini_repeater` image uses 97.1 % of its flash with the fork (91.3 % with stock): 6660 bytes are left.

### Building and testing

```
pio run -e RAK_4631_repeater          # or any other repeater environment
pio test -e native                    # host tests (googletest)
pio test -e native_asan               # channel, hop and path1 filter tests with AddressSanitizer and UBSan
pio test -e native_crypto             # channel filter with the real firmware crypto
```

The filter code is in `src/helpers/chfilter/`, `src/helpers/hopfilter/` and `src/helpers/pathfilter/`. The host tests are
`test/test_channel_filter*`, `test/test_hop_filter`, `test/test_path_filter*`, `test/test_flood_max_prefs`,
`test/test_routing_policy` and `test/test_update_defaults`. The design of the filters is in
[docs/hop_filter.md](docs/hop_filter.md) and [docs/path1_filter.md](docs/path1_filter.md) (German).

## About MeshCore

MeshCore is a lightweight, portable C++ library that enables multi-hop packet routing for embedded projects using LoRa and other packet radios. It is designed for developers who want to create resilient, decentralized communication networks that work without the internet.

## 🔍 What is MeshCore?

MeshCore now supports a range of LoRa devices, allowing for easy flashing without the need to compile firmware manually. Users can flash a pre-built binary using tools like Adafruit ESPTool and interact with the network through a serial console.
MeshCore provides the ability to create wireless mesh networks, similar to Meshtastic and Reticulum but with a focus on lightweight multi-hop packet routing for embedded projects. Unlike Meshtastic, which is tailored for casual LoRa communication, or Reticulum, which offers advanced networking, MeshCore balances simplicity with scalability, making it ideal for custom embedded solutions, where devices (nodes) can communicate over long distances by relaying messages through intermediate nodes. This is especially useful in off-grid, emergency, or tactical situations where traditional communication infrastructure is unavailable.

## ⚡ Key Features

* Multi-Hop Packet Routing
  * Devices can forward messages across multiple nodes, extending range beyond a single radio's reach.
  * Supports up to a configurable number of hops to balance network efficiency and prevent excessive traffic.
  * Nodes use fixed roles where "Companion" nodes are not repeating messages at all to prevent adverse routing paths from being used.
* Supports LoRa Radios – Works with Heltec, RAK Wireless, and other LoRa-based hardware.
* Decentralized & Resilient – No central server or internet required; the network is self-healing.
* Low Power Consumption – Ideal for battery-powered or solar-powered devices.
* Simple to Deploy – Pre-built example applications make it easy to get started.

## 🎯 What Can You Use MeshCore For?

* Off-Grid Communication: Stay connected even in remote areas.
* Emergency Response & Disaster Recovery: Set up instant networks where infrastructure is down.
* Outdoor Activities: Hiking, camping, and adventure racing communication.
* Tactical & Security Applications: Military, law enforcement, and private security use cases.
* IoT & Sensor Networks: Collect data from remote sensors and relay it back to a central location.

## 🚀 How to Get Started

- Watch the [MeshCore QuickStart Playlist](https://www.youtube.com/watch?v=iaFltojJrAc&list=PLshzThxhw4O4WU_iZo3NmNZOv6KMrUuF9) by The Comms Channel
- Watch the [MeshCore Technical Presentation](https://www.youtube.com/watch?v=OwmkVkZQTf4) by Liam Cottle.
- Read through our [Frequently Asked Questions](./docs/faq.md) and [Documentation](https://docs.meshcore.io).
- Flash the MeshCore firmware on a supported device.
- Connect with a supported client.

For developers:

- Install [PlatformIO](https://docs.platformio.org) in [Visual Studio Code](https://code.visualstudio.com).
- Clone and open the MeshCore repository in Visual Studio Code.
- For the LilyGO T3 STM32, see the [board build and flashing guide](./variants/lilygo_t3_stm32/README.md).
- See the example applications you can modify and run:
  - [Companion Radio](./examples/companion_radio) - For use with an external chat app, over BLE, USB or Wi-Fi.
  - [KISS Modem](./examples/kiss_modem) - Serial KISS protocol bridge for host applications. ([protocol docs](./docs/kiss_modem_protocol.md))
  - [Simple Repeater](./examples/simple_repeater) - Extends network coverage by relaying messages.
  - [Simple Room Server](./examples/simple_room_server) - A simple BBS server for shared Posts.
  - [Simple Secure Chat](./examples/simple_secure_chat) - Secure terminal based text communication between devices.
  - [Simple Sensor](./examples/simple_sensor) - Remote sensor node with telemetry and alerting.

The Simple Secure Chat example can be interacted with through the Serial Monitor in Visual Studio Code, or with a Serial USB Terminal on Android.

## ⚡️ MeshCore Flasher

We have prebuilt firmware ready to flash on supported devices.

- Launch https://meshcore.io/flasher
- Select a supported device
- Flash one of the firmware types:
  - Companion, Repeater or Room Server
- Once flashing is complete, you can connect with one of the MeshCore clients below.

## 📱 MeshCore Clients

**Companion Firmware**

The companion firmware can be connected to via BLE, USB or Wi-Fi depending on the firmware type you flashed.

- Web: https://app.meshcore.nz
- Android: https://play.google.com/store/apps/details?id=com.liamcottle.meshcore.android
- iOS: https://apps.apple.com/us/app/meshcore/id6742354151?platform=iphone
- NodeJS: https://github.com/liamcottle/meshcore.js
- Python: https://github.com/fdlamotte/meshcore-cli

**Repeater and Room Server Firmware**

The repeater and room server firmware can be set up via USB in the web config tool.

- https://config.meshcore.io

They can also be managed via LoRa in the mobile app by using the Remote Management feature.

## 🛠 Hardware Compatibility

MeshCore is designed for devices listed in the [MeshCore Flasher](https://meshcore.io/flasher)

## 📜 License

MeshCore is open-source software released under the MIT License. You are free to use, modify, and distribute it for personal and commercial projects.

## Contributing

Please submit PR's using 'dev' as the base branch!
For minor changes just submit your PR and we'll try to review it, but for anything more 'impactful' please open an Issue first and start a discussion. It is better to sound out what it is you want to achieve first, and try to come to a consensus on what the best approach is, especially when it impacts the structure or architecture of this codebase.

Here are some general principles you should try to adhere to:
* Keep it simple. Please, don't think like a high-level lang programmer. Think embedded, and keep code concise, without any unnecessary layers.
* No dynamic memory allocation, except during setup/begin functions.
* Use the same brace and indenting style that's in the core source modules. (A .clang-format is probably going to be added soon, but please do NOT retroactively re-format existing code. This just creates unnecessary diffs that make finding problems harder)

Help us prioritize! Please react with thumbs-up to issues/PRs you care about most. We look at reaction counts when planning work.

### Running unit tests

To run unit tests, run the following command:

```bash
pio test --environment native --verbose
```

## Road-Map / To-Do

There are a number of fairly major features in the pipeline, with no particular time-frames attached yet. In very rough chronological order:
- [X] Companion radio: UI redesign
- [X] Repeater + Room Server: add ACL's (like Sensor Node has)
- [X] Standardise Bridge mode for repeaters
- [ ] Repeater/Bridge: Standardise the Transport Codes for zoning/filtering
- [X] Core + Repeater: enhanced zero-hop neighbour discovery
- [ ] Core: round-trip manual path support
- [ ] Companion + Apps: support for multiple sub-meshes (and 'off-grid' client repeat mode)
- [ ] Core + Apps: support for LZW message compression
- [ ] Core: dynamic CR (Coding Rate) for weak vs strong hops
- [ ] Core: new framework for hosting multiple virtual nodes on one physical device
- [ ] V2 protocol spec: discussion and consensus around V2 packet protocol, including path hashes, new encryption specs, etc

## 📞 Get Support

- Report bugs and request features on the [GitHub Issues](https://github.com/meshcore-dev/meshcore/issues) page.
- Find additional guides and components on [my site](https://buymeacoffee.com/ripplebiz).
- Join [MeshCore Discord](https://meshcore.gg) to chat with the developers and get help from the community.
