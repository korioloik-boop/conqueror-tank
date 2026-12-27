"""Compile the production ESP32 session state with a host clock/mutex."""
import os
from pathlib import Path
import subprocess


def test_operator_session(tmp_path):
    exe=tmp_path/("operator.exe" if os.name=="nt" else "operator")
    subprocess.run([os.environ.get("CXX") or "c++","-std=c++17","-Wall","-Wextra","-Werror",
                    str(Path(__file__).with_name("operator_session.cpp")),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
