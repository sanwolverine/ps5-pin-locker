#!/usr/bin/env python3
"""Send a compiled PS5 ELF payload to ps5-payload-elfldr over TCP (port 9021)."""
import argparse
import os
import socket
import sys


def main() -> int:
    parser = argparse.ArgumentParser(description="Send ELF payload to PS5 elfldr")
    parser.add_argument("elf", help="Path to compiled .elf payload")
    parser.add_argument("--host", required=True, help="PS5 IP address or hostname")
    parser.add_argument("--port", type=int, default=9021, help="elfldr port (default: 9021)")
    args = parser.parse_args()

    if not os.path.isfile(args.elf):
        print(f"Error: file not found: {args.elf}", file=sys.stderr)
        return 1

    with open(args.elf, "rb") as fp:
        data = fp.read()

    if data[:4] != b"\x7fELF":
        print(f"Error: {args.elf} is not a valid ELF binary", file=sys.stderr)
        return 1

    print(f"Sending {args.elf} ({len(data)} bytes) to {args.host}:{args.port}...")
    with socket.create_connection((args.host, args.port), timeout=10) as sock:
        sock.sendall(data)
    print("Payload sent successfully.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
