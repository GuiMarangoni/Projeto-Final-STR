"""
sysview_bridge.py — ponte entre o aplicativo SEGGER SystemView e o Renode.

    SystemView (gravador IP, 127.0.0.1:19112) <-> ponte <-> Renode (LPUART1, 127.0.0.1:19111)

Por que existe: o SystemView 4.x lê o hello do alvo (32 bytes) com um único
recv() e desiste se vierem menos ("Failed to receive target HELLO Message").
Uma placa com IP envia os 32 bytes num pacote só, mas no Renode a resposta
sai pela UART emulada e chega fatiada em vários pacotes TCP. A ponte:
  1. repassa o hello do SystemView ao alvo;
  2. junta a resposta inteira do alvo (32 bytes, ou 4 no formato "SV")
     e a entrega de uma vez;
  3. depois repassa os dados do alvo sem alteração e os comandos do
     SystemView sem o byte de tamanho que o gravador IP põe antes de cada um
     (01 01 = START, 02 80 00 = GET_MODULE 0); o alvo usa o protocolo da
     UART, sem esse prefixo, e leria o tamanho 02 como STOP;
  4. quando o SystemView desconecta, envia STOP ao alvo, esvazia a conexão
     e a fecha de forma ordenada (um reset da conexão faz o Renode parar de
     aceitar novas conexões na porta).
Aceita várias sessões seguidas, sem reiniciar o Renode.

Uso (com o Renode já rodando o firmware):
    python tools/sysview_bridge.py [--listen 19112] [--target 19111]
No SystemView: Target > Recorder Configuration > IP, 127.0.0.1, porta 19112.
"""
import argparse
import socket
import sys
import threading
import time

CMD_STOP = 2


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def recv_exact(s, n, timeout):
    """Recebe exatamente n bytes (ou menos, se der timeout/EOF)."""
    s.settimeout(timeout)
    buf = b""
    try:
        while len(buf) < n:
            chunk = s.recv(n - len(buf))
            if not chunk:
                break
            buf += chunk
    except socket.timeout:
        pass
    return buf


def drain(s, quiet=0.3, limit=3.0):
    s.settimeout(quiet)
    t0 = time.time()
    try:
        while time.time() - t0 < limit:
            if not s.recv(65536):
                break
    except OSError:
        pass


def pump(src, dst, done):
    """Repassa src -> dst sem alteração (dados do alvo para o SystemView)."""
    try:
        src.settimeout(None)
        while True:
            data = src.recv(65536)
            if not data:
                break
            dst.sendall(data)
    except OSError:
        pass
    done.set()


def pump_commands(src, dst, done, framed, verbose):
    """Comandos do SystemView para o alvo.

    No gravador IP, cada comando vem precedido de um byte de tamanho
    (ex.: 01 01 = START; 02 80 00 = GET_MODULE 0). O alvo fala o protocolo
    da UART, sem esse prefixo: repassado como está, o tamanho 02 seria lido
    como STOP. Por isso, com 'framed', o prefixo é removido."""
    buf = b""
    try:
        src.settimeout(None)
        while True:
            data = src.recv(65536)
            if not data:
                break
            if verbose:
                log("comando do SystemView: %s" % data.hex(" "))
            if not framed:
                dst.sendall(data)
                continue
            buf += data
            while buf and len(buf) >= 1 + buf[0]:
                n = buf[0]
                if n:
                    dst.sendall(buf[1:1 + n])
                buf = buf[1 + n:]
    except OSError:
        pass
    done.set()


def session(host_sock, target_addr, verbose=False):
    try:
        tgt = socket.create_connection(target_addr, timeout=5)
    except OSError as e:
        log("não foi possível conectar no Renode %s:%d: %s" % (target_addr + (e,)))
        host_sock.close()
        return
    try:
        drain(tgt)                                   # restos de sessão anterior
        # hello do host: "SV"+2 (4 bytes) ou "SEGGER SystemView ..." (32 bytes)
        head = recv_exact(host_sock, 2, 10.0)
        if len(head) < 2:
            log("o SystemView não enviou o hello")
            return
        size = 4 if head == b"SV" else 32
        hello = head + recv_exact(host_sock, size - 2, 5.0)
        tgt.sendall(hello)
        reply = recv_exact(tgt, size, 5.0)
        if len(reply) < size:
            log("o alvo não respondeu ao hello (recebido %r). O Renode está rodando (start)?" % reply)
            return
        host_sock.sendall(reply)                     # resposta inteira, de uma vez
        log("sessão iniciada: %r" % reply.rstrip(b"\0").decode("latin-1"))

        done = threading.Event()
        threading.Thread(target=pump_commands,
                         args=(host_sock, tgt, done, size == 32, verbose),
                         daemon=True).start()
        threading.Thread(target=pump, args=(tgt, host_sock, done), daemon=True).start()
        done.wait()
    finally:
        try:
            tgt.settimeout(2.0)
            tgt.sendall(bytes([CMD_STOP]))
            drain(tgt)
            tgt.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        tgt.close()
        host_sock.close()
        log("sessão encerrada")


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except (AttributeError, ValueError):
        pass
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--listen", type=int, default=19112, help="porta para o SystemView")
    ap.add_argument("--target", type=int, default=19111, help="porta da LPUART1 no Renode")
    ap.add_argument("--host", default="127.0.0.1", help="endereço do Renode")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="mostra os comandos recebidos do SystemView")
    args = ap.parse_args()

    srv = socket.socket()
    if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
        # Windows: SO_REUSEADDR deixaria duas pontes escutarem na mesma porta
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
    else:
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        srv.bind(("127.0.0.1", args.listen))
    except OSError as e:
        raise SystemExit("porta %d em uso (outra ponte já está aberta?): %s" % (args.listen, e))
    srv.listen(1)
    log("ponte SystemView: 127.0.0.1:%d -> %s:%d (Ctrl+C para sair)"
        % (args.listen, args.host, args.target))
    try:
        while True:
            c, addr = srv.accept()
            c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            log("SystemView conectou")
            session(c, (args.host, args.target), args.verbose)   # uma sessão por vez
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
