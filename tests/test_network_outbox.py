"""Compile the production fixed-size transport state, independent of sockets."""
import os
from pathlib import Path
import subprocess


def test_network_outbox(tmp_path):
    exe=tmp_path/("network_outbox.exe" if os.name=="nt" else "network_outbox")
    subprocess.run([os.environ.get("CXX") or "c++","-std=c++17","-Wall","-Wextra","-Werror",
                    str(Path(__file__).with_name("network_outbox.cpp")),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
