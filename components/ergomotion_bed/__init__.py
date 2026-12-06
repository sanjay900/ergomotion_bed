"""ESPHome component for Keeson MC120PR / MC122SP based adjustable beds
(Ergomotion, Serta, Tempur, GhostBed, Askona, Sealy, ...).

Talks to the bed's single-wire half-duplex UART bus (38400 8E1) using ONE
ESP32 GPIO in open-drain mode with the UART TX and RX signals both routed to
it through the GPIO matrix, so no external diode is needed.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.const import CONF_ID, CONF_PIN

CODEOWNERS = []
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["sensor", "binary_sensor", "button", "cover", "number"]
MULTI_CONF = True

CONF_ERGOMOTION_BED_ID = "ergomotion_bed_id"
CONF_TX_DELAY = "tx_delay"
CONF_STOP_DURATION = "stop_duration"
CONF_PRESET_START_TIMEOUT = "preset_start_timeout"

ergomotion_bed_ns = cg.esphome_ns.namespace("ergomotion_bed")
ErgomotionBed = ergomotion_bed_ns.class_("ErgomotionBed", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ErgomotionBed),
        cv.Required(CONF_PIN): pins.internal_gpio_output_pin_schema,
        # Quiet time after the bed's last byte before we inject a command.
        cv.Optional(CONF_TX_DELAY, default="5ms"): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(max=cv.TimePeriod(milliseconds=100)),
        ),
        # How long all-zero "full stop" frames are sent after a stop request
        # or after a cover finishes moving.
        cv.Optional(
            CONF_STOP_DURATION, default="600ms"
        ): cv.positive_time_period_milliseconds,
        # How long a preset (Zero-G / Flat) command is repeated waiting for the
        # bed to report that it started moving on its own.
        cv.Optional(
            CONF_PRESET_START_TIMEOUT, default="3s"
        ): cv.positive_time_period_milliseconds,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    pin = await cg.gpio_pin_expression(config[CONF_PIN])
    cg.add(var.set_pin(pin))
    cg.add(var.set_tx_delay(config[CONF_TX_DELAY]))
    cg.add(var.set_stop_duration(config[CONF_STOP_DURATION]))
    cg.add(var.set_preset_start_timeout(config[CONF_PRESET_START_TIMEOUT]))
