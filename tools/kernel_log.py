"""Read current printk console records and historical ReliefNT boot logs."""
import re


def component(name):
    """Match a subsystem prefix without adding a capture group."""
    spelling = r"(?:reliefnt|ntclks)" if name == "reliefnt" else re.escape(name)
    return rf"(?:\[{spelling}\] |{spelling}: )"


BOOT_COMPLETE = re.compile(component("reliefnt") + r"boot complete:")
PID_ONE = re.compile(component("reliefnt") + r"PID 1 path=")
TIMESTAMP = r"\[ *[0-9]+\.[0-9]{1,6}\] "
SGR = re.compile(r"\x1b\[[0-9;]*m")
CONSOLE_PREFIX = re.compile(r"^(?:<[0-9]{1,4}>)?" + TIMESTAMP)
SYSLOG_CONSOLE = re.compile(r"<([0-9]{1,4})>" + TIMESTAMP + r"([^\x00-\x1f\x7f]*)")


def normalize_diagnostic(line):
    """Strip presentation fields and keep the historical component keys."""
    line = CONSOLE_PREFIX.sub("", SGR.sub("", line))
    line = re.sub(r"^\[(?:DEBUG|INFO|WARN|ERROR|FATAL)\] ", "", line)
    return re.sub(r"^([A-Za-z0-9_.-]{1,32}): ", r"[\1] ", line)
