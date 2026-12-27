import sys, pathlib
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
from tankctl import build_cmd, parse_reply, DIRS, MODES

def test_build_cmd_minimal():
    assert build_cmd(100) == '{"H":"t","N":100}'

def test_build_cmd_fields_and_tag():
    assert build_cmd(102, tag="a", D1=3) == '{"H":"a","N":102,"D1":3}'

def test_build_cmd_drops_none():
    assert build_cmd(5, D1=1, D2=None) == '{"H":"t","N":5,"D1":1}'

def test_parse_reply_value():
    assert parse_reply("{d_37}") == ("d", "37")

def test_parse_reply_ok():
    assert parse_reply("{a_ok}") == ("a", "ok")

def test_dirs_complete():
    assert DIRS == {"fwd": 1, "back": 2, "left": 3, "right": 4,
                    "fl": 5, "bl": 6, "fr": 7, "br": 8, "stop": 9}

def test_modes_complete():
    assert MODES == {"line": 1, "obstacle": 2, "follow": 3, "standby": None}

def test_ws_url_with_and_without_token():
    from tankctl import ws_url
    sid="a"*32
    assert ws_url("conqueror.local","",sid)=="ws://conqueror.local:82/ws?sid="+sid
    assert ws_url("1.2.3.4","abc",sid)=="ws://1.2.3.4:82/ws?sid="+sid+"&k=abc"
    assert ws_url("conqueror.local","")!=ws_url("conqueror.local","")
