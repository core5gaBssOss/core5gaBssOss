#!/usr/bin/env python3
"""ADR-0746: forward 127.0.0.1 ports to the CI job's service containers.

Runs inside the test container that scripts/ci/run-in-job-network.sh starts. Each argument is
LOCAL_PORT=HOST:PORT: listen on 127.0.0.1:LOCAL_PORT and relay every connection to HOST:PORT (a
service alias on the job's Docker network). The integration tests and the NFs they spawn keep the
127.0.0.1 ports the workflow has always used (localhost:15434 for postgres-chf, and so on), so no
test changes. Writes READY to stdout once every port listens.
"""

import asyncio
import sys


async def pipe(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
    try:
        while data := await reader.read(65536):
            writer.write(data)
            await writer.drain()
    except (ConnectionError, OSError):
        pass
    finally:
        try:
            writer.close()
        except (ConnectionError, OSError):
            pass


def handler(host: str, port: int):
    async def handle(c_reader: asyncio.StreamReader, c_writer: asyncio.StreamWriter) -> None:
        try:
            s_reader, s_writer = await asyncio.open_connection(host, port)
        except OSError:
            c_writer.close()
            return
        await asyncio.gather(pipe(c_reader, s_writer), pipe(s_reader, c_writer))

    return handle


def parse(arg: str) -> tuple[int, str, int]:
    local, _, target = arg.partition("=")
    host, _, port = target.rpartition(":")
    if not local.isdigit() or not host or not port.isdigit():
        raise SystemExit(f"loopback_forward: bad mapping {arg!r}, want LOCAL_PORT=HOST:PORT")
    return int(local), host, int(port)


async def main(args: list[str]) -> None:
    servers = []
    for local, host, port in map(parse, args):
        servers.append(await asyncio.start_server(handler(host, port), "127.0.0.1", local))
    print("READY", flush=True)
    await asyncio.gather(*(s.serve_forever() for s in servers))


if __name__ == "__main__":
    asyncio.run(main(sys.argv[1:]))
