import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import cover, number
from esphome.const import CONF_ICON, CONF_MODE, CONF_NAME, UNIT_PERCENT

from . import CONF_ERGOMOTION_BED_ID, ErgomotionBed, ergomotion_bed_ns

DEPENDENCIES = ["ergomotion_bed"]

CONF_MOTOR = "motor"
CONF_MIN_POSITION = "min_position"
CONF_MAX_POSITION = "max_position"
CONF_TRAVEL_TIMEOUT = "travel_timeout"
CONF_STALL_TIMEOUT = "stall_timeout"
CONF_RAISE_NUMBER = "raise_number"

ErgomotionCover = ergomotion_bed_ns.class_(
    "ErgomotionCover", cover.Cover, cg.Parented.template(ErgomotionBed)
)
ErgomotionRaiseNumber = ergomotion_bed_ns.class_("ErgomotionRaiseNumber", number.Number)
Motor = ergomotion_bed_ns.enum("Motor", is_class=True)
MOTORS = {"head": Motor.HEAD, "foot": Motor.FOOT}
# No cover device class fits a bed, so give each motor a default icon instead
# of Home Assistant's generic window shade.
MOTOR_ICONS = {"head": "mdi:bed-king", "foot": "mdi:foot-print"}


def _default_raise_number(config):
    """Give every positionable cover a matching "<name> raise" slider unless
    `raise_number: false`. Runs before schema validation so the defaults are
    validated like user input."""
    if not isinstance(config, dict):
        return config
    config = config.copy()
    raise_cfg = config.get(CONF_RAISE_NUMBER, {})
    if raise_cfg is False:
        config.pop(CONF_RAISE_NUMBER)
        return config
    if CONF_MAX_POSITION not in config:
        if CONF_RAISE_NUMBER in config:
            raise cv.Invalid(f"{CONF_RAISE_NUMBER} needs {CONF_MAX_POSITION} to be set")
        return config
    raise_cfg = raise_cfg.copy() if isinstance(raise_cfg, dict) else {}
    name = config.get(CONF_NAME)
    raise_cfg.setdefault(CONF_NAME, f"{name} raise" if name else "Raise")
    raise_cfg.setdefault(CONF_MODE, "slider")
    icon = MOTOR_ICONS.get(str(config.get(CONF_MOTOR, "")).lower())
    if icon:
        raise_cfg.setdefault(CONF_ICON, icon)
    config[CONF_RAISE_NUMBER] = raise_cfg
    return config


def _validate(config):
    config.setdefault(CONF_ICON, MOTOR_ICONS[config[CONF_MOTOR]])
    if CONF_MAX_POSITION in config and config[CONF_MAX_POSITION] <= config[CONF_MIN_POSITION]:
        raise cv.Invalid(f"{CONF_MAX_POSITION} must be greater than {CONF_MIN_POSITION}")
    return config


CONFIG_SCHEMA = cv.All(
    _default_raise_number,
    cover.cover_schema(ErgomotionCover).extend(
        {
            cv.GenerateID(CONF_ERGOMOTION_BED_ID): cv.use_id(ErgomotionBed),
            cv.Required(CONF_MOTOR): cv.enum(MOTORS, lower=True),
            # Raw position reported when fully down (at/below = "closed").
            cv.Optional(CONF_MIN_POSITION, default=0): cv.int_range(0, 65535),
            # Raw position reported when fully up. Setting this enables
            # percentage positioning (set_position) in Home Assistant.
            cv.Optional(CONF_MAX_POSITION): cv.int_range(1, 65535),
            # Hard limit on how long one move command is held.
            cv.Optional(
                CONF_TRAVEL_TIMEOUT, default="40s"
            ): cv.positive_time_period_milliseconds,
            # Stop if the reported position hasn't changed for this long
            # (end of travel reached).
            cv.Optional(
                CONF_STALL_TIMEOUT, default="1500ms"
            ): cv.positive_time_period_milliseconds,
            # 0-100 % slider that fills as the motor rises (see _default_raise_number).
            cv.Optional(CONF_RAISE_NUMBER): number.number_schema(
                ErgomotionRaiseNumber, unit_of_measurement=UNIT_PERCENT
            ),
        }
    ),
    _validate,
)


async def to_code(config):
    var = await cover.new_cover(config)
    await cg.register_parented(var, config[CONF_ERGOMOTION_BED_ID])
    cg.add(var.set_motor(config[CONF_MOTOR]))
    cg.add(var.set_min_position(config[CONF_MIN_POSITION]))
    if CONF_MAX_POSITION in config:
        cg.add(var.set_max_position(config[CONF_MAX_POSITION]))
    cg.add(var.set_travel_timeout(config[CONF_TRAVEL_TIMEOUT]))
    cg.add(var.set_stall_timeout(config[CONF_STALL_TIMEOUT]))
    if CONF_RAISE_NUMBER in config:
        num = await number.new_number(
            config[CONF_RAISE_NUMBER], min_value=0, max_value=100, step=1
        )
        cg.add(num.set_cover(var))
        cg.add(var.set_raise_number(num))
    bed = await cg.get_variable(config[CONF_ERGOMOTION_BED_ID])
    cg.add(bed.register_cover(var))
