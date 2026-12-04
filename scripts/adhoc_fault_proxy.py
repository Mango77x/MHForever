#!/usr/bin/env python3
"""Loopback-only TCP fault fixture for the ad hoc reference server.

Writes are deliberately split and paced. TCP may coalesce writes, so this
does not claim to control IP packet boundaries or simulate TCP packet loss.
"""
import argparse
import asyncio
from contextlib import suppress


async def forward(reader, writer, chunk_size, delay):
    forwarded = 0
    while data := await reader.read(chunk_size):
        await asyncio.sleep(delay)
        # One bounded pause on bulk relay transfers, not on control traffic.
        if chunk_size > 7 and forwarded < 32768 <= forwarded + len(data):
            await asyncio.sleep(0.075)
        writer.write(data)
        await writer.drain()
        forwarded += len(data)
    if writer.can_write_eof():
        writer.write_eof()


async def serve(control_port, proxy_port):
    active = 0

    async def handle(reader, writer, target, chunk_size):
        nonlocal active
        if active >= 32:
            writer.close()
            await writer.wait_closed()
            return
        active += 1
        upstream = None
        tasks = []
        try:
            incoming, upstream = await asyncio.wait_for(
                asyncio.open_connection("127.0.0.1", target, limit=16384), timeout=5
            )
            tasks = [
                asyncio.create_task(forward(reader, upstream, chunk_size, 0.001)),
                asyncio.create_task(forward(incoming, writer, chunk_size, 0.001)),
            ]
            await asyncio.gather(*tasks)
        except (OSError, asyncio.TimeoutError):
            pass
        finally:
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)
            for stream in (writer, upstream):
                if stream is not None:
                    stream.close()
                    with suppress(OSError, asyncio.TimeoutError):
                        await asyncio.wait_for(stream.wait_closed(), timeout=2)
            active -= 1

    control = await asyncio.start_server(
        lambda r, w: handle(r, w, control_port, 7), "127.0.0.1", proxy_port, limit=16384
    )
    async with control:
        relay = await asyncio.start_server(
            lambda r, w: handle(r, w, control_port + 1, 1024), "127.0.0.1", proxy_port + 1, limit=16384
        )
        async with relay:
            print("loopback fault proxy ready", flush=True)
            await asyncio.gather(control.serve_forever(), relay.serve_forever())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server-port", type=int, default=27312)
    parser.add_argument("--proxy-port", type=int, default=27322)
    args = parser.parse_args()
    if not all(1 <= port < 65535 for port in (args.server_port, args.proxy_port)):
        parser.error("ports must be between 1 and 65534")
    if abs(args.server_port - args.proxy_port) < 2:
        parser.error("server and proxy port pairs must not overlap")
    asyncio.run(serve(args.server_port, args.proxy_port))


if __name__ == "__main__":
    main()
