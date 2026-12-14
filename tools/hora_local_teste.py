#!/usr/bin/env python3
"""The test setup of the owner account's time zone (T23.2 of the time zone, spec devui.1 §13l, P83), with no cloud: a board
running examples/hora-local built with sdkconfig.teste (CONFIG_DEVUI_TEST_HOOKS, no network) gets PREFS through its
serial console (devui_test_prefs: the SDK's whole path but the wire) and answers the local time of chosen instants by
its own localtime(). Each answer is compared with Python's zoneinfo, so the board's newlib is measured against the IANA
database, the transitions of each zone in a year included (one second before, at, and one after each).

    python tools/hora_local_teste.py PORT [--year 2027] [--log FILE]

Needs pyserial and the IANA database for zoneinfo (the tzdata package where the system has none). The board is reset
once at the start (RTS) and once more to prove that the zone kept in the NVS is applied at boot.

The checks:
  1. each zone's PREFS is taken, and localtime() gives zoneinfo's local time and offset around every transition of the
     year (São Paulo, New York, Lisbon, Dublin, Kolkata, Lord Howe, Chatham, and the RFC 8536 hours: Nuuk's /-1,
     Jerusalem's /26 and Gaza's /50); the port declines a rule with a signed transition time (Nuuk's /-1, which the
     newlib reads wrong): then the TZ must be the firmware's (UTC in the example), and any other zone declined fails;
  2. control of the scope: a PREFS with a malformed POSIX_TZ (EST5EDT, summer time with no dates) is refused and the
     zone before it stays, in localtime() and in what the SDK keeps;
  3. the zone kept survives a reset: at boot, with no cloud, the SDK applies the one of the NVS.
Exit 0 when all hold, 1 otherwise."""

import argparse
import datetime as dt
import re
import sys
import time
import zoneinfo

import serial

ZONES = [
    ("America/Sao_Paulo", "<-03>3", "pt-BR"),
    ("America/New_York", "EST5EDT,M3.2.0,M11.1.0", "en"),
    ("Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0", "pt-BR"),
    ("Europe/Dublin", "IST-1GMT0,M10.5.0,M3.5.0/1", "en"),
    ("Asia/Kolkata", "IST-5:30", "en"),
    ("Australia/Lord_Howe", "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", "en"),
    ("Pacific/Chatham", "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45", "en"),
    ("America/Nuuk", "<-02>2<-01>,M3.5.0/-1,M10.5.0/0", "en"),
    ("Asia/Jerusalem", "IST-2IDT,M3.4.4/26,M10.5.0", "en"),
    ("Asia/Gaza", "EET-2EEST,M3.4.4/50,M10.4.4/50", "en"),
]
ANSI = re.compile(r"\x1b\[[0-9;]*m")


class Board:
    def __init__(self, port, log):
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, 115200, 0.1
        self.s.dtr = False
        self.s.rts = False
        self.s.open()
        self.log = log
        self.buf = ""

    def reset(self):
        """EN low and back (the CH34x/CP210x of a DevKit), then the console's ready line."""
        self.s.dtr = False
        self.s.rts = True
        time.sleep(0.15)
        self.s.rts = False
        return self.wait(r"TESTE pronta", 20)

    def lines(self, secs):
        end = time.time() + secs
        while time.time() < end:
            data = self.s.read(512)
            if not data:
                continue
            text = data.decode("utf-8", "replace")
            if self.log:
                self.log.write(text)
            self.buf += text
            while "\n" in self.buf:
                line, self.buf = self.buf.split("\n", 1)
                yield ANSI.sub("", line).strip()

    def wait(self, pattern, secs=5):
        rx = re.compile(pattern)
        for line in self.lines(secs):
            m = rx.search(line)
            if m:
                return m
        return None

    def ask(self, cmd, pattern, secs=5):
        self.s.write((cmd + "\n").encode("ascii"))
        return self.wait(pattern, secs)


def expected(zone, t):
    z = zoneinfo.ZoneInfo(zone)
    lt = dt.datetime.fromtimestamp(t, z)
    off = int(lt.utcoffset().total_seconds())
    sign = "-" if off < 0 else "+"
    off = abs(off)
    return f"{lt:%Y-%m-%d %H:%M:%S} {sign}{off // 3600:02d}{off % 3600 // 60:02d} dst={1 if lt.dst() else 0}"


def instants(zone, year):
    """Every transition of the year (by the offset, hour by hour, then to the second), one second before, at and after;
    and two quiet instants, in January and July."""
    z = zoneinfo.ZoneInfo(zone)
    start = int(dt.datetime(year, 1, 1, tzinfo=dt.timezone.utc).timestamp())
    end = int(dt.datetime(year + 1, 1, 1, tzinfo=dt.timezone.utc).timestamp())

    def off(t):
        return dt.datetime.fromtimestamp(t, z).utcoffset()

    out = [start + 14 * 86400, start + 195 * 86400]
    t = start
    while t < end:
        if off(t) != off(t + 3600):
            lo, hi = t, t + 3600
            while hi - lo > 1:
                mid = (lo + hi) // 2
                if off(mid) == off(t):
                    lo = mid
                else:
                    hi = mid
            out += [hi - 1, hi, hi + 1]
        t += 3600
    return out


def check_zone(b, zone, posix, locale, year, fails):
    m = b.ask(f"prefs {zone} {posix} {locale}", r"TESTE prefs (\w+)")
    if not m or m.group(1) != "aceito":
        fails.append(f"{zone}: PREFS não aceito ({m.group(0) if m else 'sem resposta'})")
        return
    m = b.ask("fuso", r"TESTE fuso (\S+) (\S+) (\S+) TZ=(\S+)")
    applied = m and m.group(4) == posix
    if not applied:
        print(f"  {zone}: o porte não aplicou a regra (TZ={m.group(4) if m else '?'}): espera-se o do firmware (UTC)")
        if zone != "America/Nuuk":
            fails.append(f"{zone}: a regra não foi aplicada, e só a de Nuuk (/-1) o porte recusa")
    bad = 0
    pts = instants(zone, year)
    for t in pts:
        m = b.ask(f"quando {t}", rf"TESTE quando {t} (.+)$")
        got = m.group(1) if m else "(sem resposta)"
        # a rule the port declines: TZ is the firmware's (none in the example: UTC)
        want = expected(zone if applied else "UTC", t)
        if got != want:
            bad += 1
            if bad <= 4:
                fails.append(f"{zone} {t}: placa {got}, zoneinfo {want}")
    if zone == "America/Nuuk" and applied:
        fails.append("America/Nuuk: o porte aplicou /-1, que a newlib lê errado")
    print(f"  {zone:22} {posix:45} {len(pts):3} instantes, {'aplicada' if applied else 'não aplicada (UTC)'}, "
          f"{'ok' if bad == 0 else f'{bad} diferentes'}")
    return applied


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("port")
    ap.add_argument("--year", type=int, default=2027)
    ap.add_argument("--log")
    a = ap.parse_args()
    log = open(a.log, "w", encoding="utf-8") if a.log else None
    b = Board(a.port, log)
    fails = []
    print(f"tzdata do PC: {zoneinfo.available_timezones() and 'ok'}; ano {a.year}")
    if not b.reset():
        print("a placa não respondeu (TESTE pronta)")
        return 1
    print("1. os fusos, nas transições do ano:")
    for zone, posix, locale in ZONES:
        check_zone(b, zone, posix, locale, a.year, fails)

    print("2. controle: POSIX_TZ malformado mantém o fuso anterior")
    check_zone(b, "America/Sao_Paulo", "<-03>3", "pt-BR", a.year, fails)
    m = b.ask("prefs America/New_York EST5EDT en", r"TESTE prefs (\w+)")
    if not m or m.group(1) != "recusado":
        fails.append(f"controle: o PREFS com EST5EDT não foi recusado ({m.group(0) if m else 'sem resposta'})")
    m = b.ask("fuso", r"TESTE fuso (\S+) (\S+) (\S+) TZ=(\S+)")
    if not m or m.group(1) != "America/Sao_Paulo" or m.group(4) != "<-03>3":
        fails.append(f"controle: o fuso guardado mudou ({m.group(0) if m else 'sem resposta'})")
    july = int(dt.datetime(a.year, 7, 1, 12, tzinfo=dt.timezone.utc).timestamp())
    m = b.ask(f"quando {july}", rf"TESTE quando {july} (.+)$")
    want = expected("America/Sao_Paulo", july)
    if not m or m.group(1) != want:
        fails.append(f"controle: localtime() saiu {m.group(1) if m else '?'} e não {want} (São Paulo)")
    else:
        print(f"  recusado; segue em São Paulo: {m.group(1)}")

    print("3. o fuso guardado vale no boot, sem nuvem")
    if not b.reset():
        fails.append("a placa não voltou do reset")
    else:
        m = b.ask("fuso", r"TESTE fuso (\S+) (\S+) (\S+) TZ=(\S+)")
        mq = b.ask(f"quando {july}", rf"TESTE quando {july} (.+)$")
        if not m or m.group(1) != "America/Sao_Paulo" or m.group(4) != "<-03>3" or not mq or mq.group(1) != want:
            fails.append(f"boot: {m.group(0) if m else '?'} / {mq.group(1) if mq else '?'}")
        else:
            print(f"  depois do reset: {m.group(0)}; {mq.group(1)}")
    for f in fails:
        print("FALHA:", f)
    print("RESULTADO:", "ok" if not fails else f"{len(fails)} falha(s)")
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
