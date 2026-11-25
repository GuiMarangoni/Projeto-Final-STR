#!/usr/bin/env python3
"""
sysview_capture.py — cliente mínimo do protocolo SEGGER SystemView (REC)
para validar o trace do MiROS sem o aplicativo SystemView.

Conecta na porta TCP onde a LPUART1 do alvo está exposta (Renode:
str-renode.resc, porta 19111), faz o handshake "SV", envia START, grava o
fluxo bruto e decodifica os pacotes para estatísticas:
  - eventos por tipo, trocas de contexto, ISRs, chamadas de API
  - pacotes de OVERFLOW (eventos perdidos no alvo)
  - nomes das tarefas, descrição do sistema e dos módulos

Uso:
  python tools/sysview_capture.py --seconds 15 --out build/trace.bin --json build/trace.json

O formato dos pacotes segue SEGGER_SYSVIEW.c (V4.12.0):
  ID < 24 : [ID][payload específico][delta de timestamp (varint)]
  ID >= 24: [ID varint][tamanho varint][payload][delta de timestamp]
"""
import argparse
import json
import socket
import sys
import time
from collections import Counter

CMD_START, CMD_STOP, CMD_GET_NUMMODULES, CMD_GET_MODULE = 1, 2, 6, 128

EVT_NAMES = {
    0: "NOP", 1: "OVERFLOW", 2: "ISR_ENTER", 3: "ISR_EXIT", 4: "TASK_START_EXEC",
    5: "TASK_STOP_EXEC", 6: "TASK_START_READY", 7: "TASK_STOP_READY",
    8: "TASK_CREATE", 9: "TASK_INFO", 10: "TRACE_START", 11: "TRACE_STOP",
    12: "SYSTIME_CYCLES", 13: "SYSTIME_US", 14: "SYSDESC", 15: "MARK_START",
    16: "MARK_STOP", 17: "IDLE", 18: "ISR_TO_SCHEDULER", 19: "TIMER_ENTER",
    20: "TIMER_EXIT", 21: "STACK_INFO", 22: "MODULEDESC", 23: "DATA_SAMPLE",
    24: "INIT", 25: "NAME_RESOURCE", 26: "PRINT_FORMATTED", 27: "NUMMODULES",
    28: "END_CALL", 29: "TASK_TERMINATE", 31: "EX",
}

# Payload dos pacotes curtos (ID < 24): sequência de 'u' (varint) e 's' (string)
SHORT_LAYOUT = {
    1: "u", 2: "u", 3: "", 4: "u", 5: "", 6: "u", 7: "uu", 8: "u", 9: "uus",
    10: "", 11: "", 12: "u", 13: "uu", 14: "s", 15: "u", 16: "u", 17: "",
    18: "", 19: "u", 20: "", 21: "uuuu", 22: "uus", 23: "uu",
}


class Truncated(Exception):
    pass


class Reader:
    def __init__(self, data):
        self.d = data
        self.i = 0

    def byte(self):
        if self.i >= len(self.d):
            raise Truncated()
        b = self.d[self.i]
        self.i += 1
        return b

    def varint(self):
        v, shift = 0, 0
        while True:
            b = self.byte()
            v |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                return v
            if shift > 35:
                raise ValueError("varint inválido na posição %d" % self.i)

    def string(self):
        n = self.byte()
        if n == 255:
            n = (self.byte() << 8) | self.byte()
        if self.i + n > len(self.d):
            raise Truncated()
        s = self.d[self.i:self.i + n].decode("latin-1")
        self.i += n
        return s


def decode(data):
    """Decodifica o fluxo; devolve dicionário de estatísticas."""
    r = Reader(data)
    st = {
        "bytes": len(data), "packets": 0, "events": Counter(), "overflows": 0,
        "dropped": 0, "tasks": {}, "sysdesc": [], "modules": [], "init": None,
        "cycles": 0, "api_events": Counter(), "decode_error": None,
        "isr_ids": Counter(), "resources": {},
    }
    module_offset = None
    while r.i < len(data):
        start = r.i
        try:
            evt = r.byte()
            if evt == 0:                       # NOP / bytes de sincronização
                st["events"]["NOP"] += 1
                continue
            if evt < 24:
                vals = []
                for kind in SHORT_LAYOUT[evt]:
                    vals.append(r.varint() if kind == "u" else r.string())
                delta = r.varint()
            else:
                r.i = start
                evt = r.varint()
                length = r.varint()
                if r.i + length > len(data):
                    raise Truncated()
                payload = data[r.i:r.i + length]
                r.i += length
                delta = r.varint()
                vals = [payload]
        except Truncated:
            break                              # pacote cortado no fim da captura
        except (KeyError, ValueError) as exc:
            st["decode_error"] = "pos %d: %s" % (start, exc)
            break

        st["packets"] += 1
        st["cycles"] += delta
        name = EVT_NAMES.get(evt, "USER")
        st["events"][name] += 1
        if evt == 1:
            st["overflows"] += 1
            st["dropped"] += vals[0]
        elif evt == 2:
            st["isr_ids"][vals[0]] += 1
        elif evt == 9:
            st["tasks"][vals[0]] = {"prio": vals[1], "name": vals[2]}
        elif evt == 14:
            st["sysdesc"].append(vals[0])
        elif evt == 22:
            st["modules"].append({"id": vals[0], "offset": vals[1], "desc": vals[2]})
            module_offset = vals[1]
            # eventos de módulo anteriores à descrição ficam contados como USER
            st["user_before_moduledesc"] = st["events"]["USER"]
        elif evt == 24:
            pr = Reader(vals[0])
            st["init"] = {"sysfreq": pr.varint(), "cpufreq": pr.varint(),
                          "rambase": pr.varint(), "idshift": pr.varint()}
        elif evt == 25:                                # NAME_RESOURCE
            pr = Reader(vals[0])
            rid = pr.varint()
            st["resources"][rid] = pr.string()
        elif evt >= 32 and module_offset is not None and evt >= module_offset:
            st["api_events"][evt - module_offset] += 1
    return st


# hello do host: "ip" = 32 bytes e comandos com prefixo de tamanho, como o
# gravador IP do SystemView 4.x (use pela ponte tools/sysview_bridge.py);
# "uart" = "SV" + versão e comandos sem prefixo, como o gravador UART
HELLO_IP = b"SEGGER SystemView V4.10.02".ljust(32, b"\0")
HELLO_UART = b"SV" + bytes([3, 0])


def capture(host, port, seconds, wait_connect, hello_mode="ip"):
    req = HELLO_IP if hello_mode == "ip" else HELLO_UART
    expect = b"SEGGER SystemView" if hello_mode == "ip" else b"SV"
    deadline = time.time() + wait_connect
    while True:
        try:
            s = socket.create_connection((host, port), timeout=2)
            break
        except OSError:
            if time.time() > deadline:
                raise SystemExit("não foi possível conectar em %s:%d" % (host, port))
            time.sleep(0.5)
    s.settimeout(0.5)
    drain(s, quiet=0.3, limit=3.0)   # restos de uma sessão anterior
    # hello do host; reenviado periodicamente porque bytes recebidos antes
    # de o alvo habilitar a UART são descartados
    hello = b""
    t0 = time.time()
    next_hello = 0.0
    while len(hello) < len(req) and time.time() - t0 < wait_connect:
        if not hello and time.time() >= next_hello:
            s.sendall(req)
            next_hello = time.time() + 2.0
        try:
            chunk = s.recv(len(req) - len(hello))
            if not chunk:
                raise SystemExit("conexão fechada durante o handshake")
            hello += chunk
        except socket.timeout:
            pass
    if not hello.startswith(expect):
        raise SystemExit("handshake falhou: recebido %r" % hello)
    hello = hello.rstrip(b"\0")

    def send_cmd(*cmd):
        # gravador IP: cada comando vai precedido do seu tamanho, como faz o
        # SystemView (o alvo só entende isso através de tools/sysview_bridge.py)
        data = bytes(cmd)
        s.sendall(bytes([len(data)]) + data if hello_mode == "ip" else data)

    send_cmd(CMD_START)
    time.sleep(0.2)
    # como o SystemView faz: nº de módulos e a descrição do módulo 0 (MiROS)
    send_cmd(CMD_GET_NUMMODULES)
    time.sleep(0.1)
    send_cmd(CMD_GET_MODULE, 0)
    buf = bytearray()
    t0 = time.time()
    while time.time() - t0 < seconds:
        try:
            chunk = s.recv(65536)
            if not chunk:
                break
            buf += chunk
        except socket.timeout:
            pass
    # STOP e esvazia a conexão até ficar em silêncio: o que o alvo enviou
    # antes de processar o STOP ficaria retido no Renode e chegaria ao
    # próximo host antes da resposta ao hello dele
    try:
        send_cmd(CMD_STOP)
        drain(s, quiet=0.5, limit=5.0)
    except OSError:
        pass
    s.close()
    return hello, bytes(buf)


def drain(s, quiet, limit):
    """Lê e descarta até 'quiet' s sem dados (no máximo 'limit' s)."""
    old = s.gettimeout()
    s.settimeout(quiet)
    t0 = time.time()
    try:
        while time.time() - t0 < limit:
            if not s.recv(65536):
                break
    except socket.timeout:
        pass
    finally:
        s.settimeout(old)


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except (AttributeError, ValueError):
        pass
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=19111)
    ap.add_argument("--seconds", type=float, default=10.0,
                    help="tempo de captura (relógio do host)")
    ap.add_argument("--wait-connect", type=float, default=60.0)
    ap.add_argument("--out", help="grava o fluxo bruto (após o handshake)")
    ap.add_argument("--json", help="grava as estatísticas em JSON")
    ap.add_argument("--decode", help="só decodifica um arquivo .bin já capturado")
    ap.add_argument("--hello", choices=("ip", "uart"), default="ip",
                    help="formato do hello: ip (32 bytes, gravador IP) ou uart (\"SV\")")
    args = ap.parse_args()

    if args.decode:
        hello, data = b"??", open(args.decode, "rb").read()
    else:
        hello, data = capture(args.host, args.port, args.seconds, args.wait_connect,
                              args.hello)
        if args.out:
            with open(args.out, "wb") as f:
                f.write(data)

    st = decode(data)
    init = st["init"] or {}
    sysfreq = init.get("sysfreq") or 0
    st["sim_seconds"] = (st["cycles"] / sysfreq) if sysfreq else None
    names = sorted(t["name"] for t in st["tasks"].values())

    print("handshake        : %r" % hello)
    print("bytes / pacotes  : %d / %d" % (st["bytes"], st["packets"]))
    print("init             : %s" % init)
    if st["sim_seconds"] is not None:
        print("tempo do alvo    : %.3f s (soma dos deltas de timestamp)" % st["sim_seconds"])
    print("sysdesc          : %s" % st["sysdesc"])
    print("módulos          : %s" % [m["desc"][:40] for m in st["modules"]])
    print("tarefas          : %s" % names)
    print("recursos         : %s" % sorted(st["resources"].values()))
    print("eventos          : %s" % dict(st["events"].most_common()))
    print("ISRs (id: n)     : %s" % dict(st["isr_ids"]))
    print("API (id: n)      : %s" % dict(sorted(st["api_events"].items())))
    print("OVERFLOW         : %d pacotes, %d eventos perdidos" % (st["overflows"], st["dropped"]))
    if st["decode_error"]:
        print("ERRO DE DECODIFICAÇÃO: %s" % st["decode_error"])

    if args.json:
        out = dict(st)
        out["events"] = dict(st["events"])
        out["api_events"] = {str(k): v for k, v in st["api_events"].items()}
        out["isr_ids"] = {str(k): v for k, v in st["isr_ids"].items()}
        out["tasks"] = {str(k): v for k, v in st["tasks"].items()}
        out["resources"] = {str(k): v for k, v in st["resources"].items()}
        out["hello"] = hello.decode("latin-1")
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(out, f, indent=2, ensure_ascii=False)

    ok = (st["packets"] > 0 and st["overflows"] == 0 and not st["decode_error"])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
