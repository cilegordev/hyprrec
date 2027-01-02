#!/usr/bin/env python3
"""Answers the few Hyprland requests hyprcapture sends. Usage: fake_hyprland.py DIR TRANSFORM"""
import json, os, socket, sys

directory, transform = sys.argv[1], int(sys.argv[2])
os.makedirs(directory, exist_ok=True)
path = os.path.join(directory, ".socket.sock")
if os.path.exists(path):
    os.unlink(path)
server = socket.socket(socket.AF_UNIX)
server.bind(path)
server.listen()
replies = {
    "j/monitors": [{"name": "HEADLESS-1", "x": 0, "y": 0, "width": 1280, "height": 720, "scale": 1.0,
                    "transform": transform, "focused": True, "activeWorkspace": {"id": 1},
                    "specialWorkspace": {"id": 0}}],
    "j/clients": [{"address": "0x55550000abcd", "mapped": True, "hidden": False, "at": [200, 150],
                   "size": [400, 300], "workspace": {"id": 1}, "focusHistoryID": 0, "floating": False,
                   "title": "test"}],
    "j/activewindow": {"address": "0x55550000abcd", "at": [200, 150], "size": [400, 300]},
    "j/getoption decoration:rounding": {"int": 10},
    "j/getoption general:col.active_border": {"custom": "ff33ccff ee00ff99 45deg"},
}
while True:
    conn, _ = server.accept()
    conn.sendall(json.dumps(replies.get(conn.recv(4096).decode(), {})).encode())
    conn.close()
