#!/usr/bin/env python3
# Between iokitd and a GPU host on this machine (mtlvk): everything passes through as it is, descriptors too, and the
# messages for the host are kept in a record (relay.py's RELAY_RECORD format, for metalhost/replay.py and for reading
# which libraries and pipelines a run makes), with no Mac anywhere.
#
#   tee.py <socket iokitd connects to> <the host's socket> <record>
#
# Start the host at its own path first (mtlvk <path>), then this, then boot with METAL_HOST_READY=1 (boot.sh leaves
# the socket to whatever listens there). Each connection iokitd makes is kept in <record>.<n>. A record holds
# Apple's shaders: it stays in the lease it was made in.
#   TEE_ONLY=<operation>,...: only those messages are kept (15,16,17,19: libraries, functions and pipelines, what
#   m2v_coverage.py reads). A whole record of the simulator's screens was 3 GB within a minute: its buffers and textures.
import array, os, socket, struct, sys, threading

HEADER = struct.Struct("<IIQ")
MAX_FDS = 16
ONLY = {int(n) for n in os.environ["TEE_ONLY"].split(",")} if os.environ.get("TEE_ONLY") else None


def receive(sock, count, fds):
    data = bytearray()
    while len(data) < count:
        piece, ancillary, _, _ = sock.recvmsg(count - len(data), socket.CMSG_SPACE(MAX_FDS * 4))
        if not piece:
            return None
        for level, kind, payload in ancillary:
            if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS:
                got = array.array("i")
                got.frombytes(payload[: len(payload) - len(payload) % 4])
                fds.extend(got)
        data += piece
    return bytes(data)


def forward_messages(source, destination, record):
    # whole messages (header, then payload), each with the descriptors that came with it
    while True:
        fds = []
        header = receive(source, 16, fds)
        if header is None:
            break
        operation, size, sequence = HEADER.unpack(header)
        payload = receive(source, size, fds) if size else b""
        if payload is None:
            break
        message = header + payload
        if fds:
            destination.sendmsg([message], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array("i", fds))])
            for fd in fds:
                os.close(fd)
        else:
            destination.sendall(message)
        if record and (ONLY is None or operation in ONLY):
            record.write(message)
    if record:
        record.close()
    for s in (source, destination):
        try:
            s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def forward_bytes(source, destination):
    while True:
        fds = []
        data, ancillary, _, _ = source.recvmsg(1 << 20, socket.CMSG_SPACE(MAX_FDS * 4))
        if not data:
            break
        for level, kind, payload in ancillary:
            if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS:
                got = array.array("i")
                got.frombytes(payload[: len(payload) - len(payload) % 4])
                fds.extend(got)
        if fds:
            destination.sendmsg([data], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array("i", fds))])
            for fd in fds:
                os.close(fd)
        else:
            destination.sendall(data)
    for s in (source, destination):
        try:
            s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def main():
    listen_path, host_path, record_path = sys.argv[1:4]
    if os.path.exists(listen_path):
        os.unlink(listen_path)
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(listen_path)
    os.chmod(listen_path, 0o777)
    server.listen(16)
    n = 0
    while True:
        client, _ = server.accept()
        host = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        host.connect(host_path)
        n += 1
        record = open("%s.%d" % (record_path, n), "wb", buffering=1 << 20)
        threading.Thread(target=forward_messages, args=(client, host, record), daemon=True).start()
        threading.Thread(target=forward_bytes, args=(host, client), daemon=True).start()


if __name__ == "__main__":
    main()
