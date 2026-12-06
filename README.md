# ergomotion_bed — ESPHome component for Keeson MC120PR / MC122SP beds

Controls Ergomotion / Serta / Tempur / GhostBed / Askona / Sealy beds that use a
Keeson MC120PR (and likely MC122SP) control box over its 4-pin UART port.
Protocol from the [Home Assistant community breakdown](https://community.home-assistant.io/t/1018253).

## Single wire, no diode

The bed's data line is a 3.3 V half-duplex bus (38400 8E1). The usual approach
uses RX on one GPIO plus a Schottky diode from TX so TX can only pull the line
low. This component instead puts **one GPIO** in open-drain mode and routes both
UART1 TX and UART1 RX to it through the ESP32 GPIO matrix. That is electrically the
same as the diode, with no extra parts.

Wiring (Mini-Fit 4-pin on the control box, latch up):

| Bed pin | Signal          | Connect to                                  |
|---------|-----------------|---------------------------------------------|
| 3       | +27–29 V        | Buck IN+ (**must be rated ≥ 32 V input**)   |
| 1       | GND             | Buck IN−, ESP32 GND                         |
| 2       | Data (3.3 V)    | ESP32 GPIO (e.g. GPIO16), directly          |
| 4       | —               | not connected                               |

Set the buck to 5.0 V **before** connecting the ESP32. Measure the idle voltage on
pin 2 first; it should be about 3.3 V. ESP32 pins are not 5 V tolerant.

Requirements: ESP32 family (any variant; esp-idf or arduino framework), ESPHome
2025.5+. The component claims **UART1**, so don't use UART1 for anything else.

## Entities

- **Covers** `Head` / `Foot`: open/close/stop. Commands repeat once per bed broadcast
  (~139 ms) until you press stop, the end of travel is reached (position stops changing),
  or `travel_timeout` expires. Then "full stop" frames are sent so the motor stops
  immediately. Set `max_position` to enable % positioning.
- **Numbers** `Head raise` / `Foot raise`: added for each cover once `max_position`
  is set. A 0–100 % slider that fills as the bed rises; HA draws cover sliders the
  other way round (full when closed). Customise with `raise_number:` (any number
  options, e.g. `name:`), or turn it off with `raise_number: false`.
- **Buttons**: `zero_g`, `flat` (sent until the bed reports it is moving by itself),
  `stop`.
- **Sensors**: raw head/foot position and load.
- **Binary sensors**: `preset_moving` (status byte 11 bit 0x04), `connected`.

Entities carry the metadata Home Assistant uses to pick cards on its own. Covers
and buttons get default icons (override with `icon:`). The raw position/load
sensors and `connected` are diagnostic, so they stay off auto-generated dashboards
and are listed under *Diagnostic* on the device page. Set `area:` under `esphome:`
so the bed shows up in that room on the Areas dashboard.

## Dashboard card

To use a hand-made card instead, paste this into a dashboard (*Edit → Add card →
Manual*). The entity IDs assume `name: bed` and the entity names from
[bed.yaml](bed.yaml). The raise sliders only exist once `max_position` is set.

```yaml
type: vertical-stack
cards:
  - type: tile
    entity: cover.bed_head
    features:
      - type: cover-open-close
  - type: tile
    entity: number.bed_head_raise
    features:
      - type: numeric-input
        style: slider
  - type: tile
    entity: cover.bed_foot
    features:
      - type: cover-open-close
  - type: tile
    entity: number.bed_foot_raise
    features:
      - type: numeric-input
        style: slider
  - type: grid
    columns: 3
    square: false
    cards:
      - type: button
        entity: button.bed_zero_g
      - type: button
        entity: button.bed_flat
      - type: button
        entity: button.bed_stop
```

## Calibrating positions

The positions are *virtual*: the box estimates them from run time and current, so
they drift. Drive to Flat, note `Head position (raw)` → `min_position`. Drive fully
up, note it → `max_position`. Same for the foot. Setting a position assumes "up"
increases the raw value. A move toward a target stops when it reaches or passes the
target, or when the motor stalls.

## Discovering more functions

Light, massage, and memory are not in the published protocol. With
`logger: level: DEBUG` the component logs status bytes 3–17 whenever they change,
so press buttons on the remote and watch. To replay a guess:

```yaml
- lambda: 'id(bed).send_raw({0x00, 0x00, 0x00, 0x00, 0x01}, 1000);'
```

`VERBOSE` logs every frame sent. A warning appears if the ESP never hears its own
transmissions echoed back, which usually means bad wiring.
