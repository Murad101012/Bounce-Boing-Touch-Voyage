#!/usr/bin/env python3
import argparse
import difflib
import re
import sys

EVENT = re.compile(r'^(import |hle |switch8 |cb |fn |fault |BCE3A |BCF74 |BD658 |stop:)')

def events(path):
    with open(path, 'r', errors='replace') as handle:
        for line in handle:
            line = line.rstrip('\n')
            if EVENT.match(line):
                yield line

def main():
    parser = argparse.ArgumentParser(description='Show the first divergence between two harness traces.')
    parser.add_argument('left')
    parser.add_argument('right')
    parser.add_argument('--context', type=int, default=3)
    parser.add_argument('--max-lines', type=int, default=80)
    args = parser.parse_args()
    left = list(events(args.left))
    right = list(events(args.right))
    diff = list(difflib.unified_diff(left, right, fromfile=args.left, tofile=args.right, n=args.context, lineterm=''))
    for line in diff[:args.max_lines]:
        print(line)
    if len(diff) > args.max_lines:
        print(f'... {len(diff) - args.max_lines} more diff lines ...')
    if diff:
        return 1
    print('traces match')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
