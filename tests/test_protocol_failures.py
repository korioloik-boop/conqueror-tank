"""Contract/fault tests of real Python proxy and CLI. Synthetic loopback only."""
import asyncio
import json
import random
import weakref
import gc
import pathlib
import sys
import pytest

ROOT=pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
sys.path.insert(0,str(ROOT))
import tank_proxy as p
import tankctl
from test_robustness import Reader, part, FRAME


@pytest.mark.parametrize("blob", [
    "", "{", "[]", "true", "null", "12", "{}", '{"N":true}', '{"N":"120"}',
    '{"N":120.5}', '{"H":"t"}', '{"N":100} trailing', '{"N":}',
])
def test_proxy_denies_invalid_json_or_n_type(blob):
    assert p._command(blob) is None


def test_proxy_length_is_utf8_bytes_not_chars():
    empty='{"H":"","N":21,"D1":2}'
    valid=empty.replace('""','"'+('a'*(95-len(empty)))+'"')
    assert len(valid.encode())==95
    assert p._command(valid)["N"]==21
    assert p._command(valid.replace("a","é",1)) is None
    assert p._command(valid.replace('""','"x"')) == p._command(valid)


@pytest.mark.xfail(strict=True, reason="JSON duplicate keys are accepted by Python parser; ESP/UNO may resolve differently")
def test_duplicate_motion_fields_should_be_rejected():
    assert p._command('{"N":120,"D1":100,"D1":999,"D2":1,"D3":100,"D4":1}') is None


@pytest.mark.parametrize("header", [
    b"Content-Length: 0\r\n\r\n",
    b"Content-Length: -1\r\n\r\n",
    b"Content-Length: 999999999\r\n\r\n",
    b"Content-Type: image/jpeg\r\n\r\n",
    b"x" * (p.MAX_HEADER+1) + b"\r\n\r\n",
])
def test_mjpeg_rejects_bad_headers(header):
    async def run():
        with pytest.raises(ValueError):
            await anext(p._iter_mjpeg(Reader([header])))
    asyncio.run(run())


def test_mjpeg_many_random_boundaries_and_partial_eof_never_publishes():
    async def run():
        rng=random.Random(1234)
        blob=part()*64+part()[:-10]
        chunks=[]
        while blob:
            k=rng.randrange(1,100)
            chunks.append(blob[:k]);blob=blob[k:]
        out=[f async for f in p._iter_mjpeg(Reader(chunks))]
        assert out==[FRAME]*64
    asyncio.run(run())


def test_mjpeg_error_does_not_yield_corrupt_frame():
    async def run():
        it=p._iter_mjpeg(Reader([part()+part(b"not-a-jpeg")]))
        assert await anext(it)==FRAME
        with pytest.raises(ValueError):await anext(it)
    asyncio.run(run())


class SlowUp:
    closed=False
    def __init__(self):self.sent=[]
    async def send_str(self,data):
        self.sent.append(data)
        await asyncio.Future()
    async def close(self):self.closed=True


def test_failed_upstream_write_does_not_acquire_pilot():
    async def run():
        hub=p.WsHub(); hub.up=SlowUp()
        pilot=object()
        assert not await hub.send(pilot,'{"N":102,"D1":1}')
        assert hub.pilot is None and hub.up.closed
    asyncio.run(run())


def test_slow_stream_subscriber_object_released_after_close():
    async def run():
        hub=p.StreamHub()
        # This test deliberately avoids external connections; the upstream
        # task waits for cancellation, and we verify actual ownership cleanup.
        async def hold():
            try:await asyncio.Future()
            finally:pass
        hub._run=hold
        refs=[]
        for _ in range(50):
            q=await hub.subscribe(); refs.append(weakref.ref(q))
            hub.unsubscribe(q); del q
            for _ in range(10):
                await asyncio.sleep(0)
                if hub.task is None:break
            assert not hub.clients and hub.task is None and hub.latest is None
        gc.collect()
        assert all(r() is None for r in refs)
    asyncio.run(run())


class FakeWS:
    def __init__(self, fragments=()):
        self.fragments=iter(fragments);self.sent=[];self.closed=False
    async def send(self,s):self.sent.append(json.loads(s))
    async def recv(self):
        try:return next(self.fragments)
        except StopIteration:await asyncio.Future()
    async def __aenter__(self):return self
    async def __aexit__(self,*_):self.closed=True


def test_cli_split_reply_and_irrelevant_tag(monkeypatch):
    async def run():
        ws=FakeWS(["{ignored_22}","{d_","150}"])
        async def connect(*_):return ws
        monkeypatch.setattr(tankctl,"ws_connect",connect)
        answer=await tankctl.ws_send("ws://mock",[tankctl.build_cmd(21,tag="d",D1=2)],want_tag="d")
        assert answer=="{d_150}" and ws.closed
    asyncio.run(run())


def test_cli_reply_timeout_closes_socket(monkeypatch):
    async def run():
        ws=FakeWS(["{irrelevant_1}"])
        async def connect(*_):return ws
        monkeypatch.setattr(tankctl,"ws_connect",connect)
        with pytest.raises(asyncio.TimeoutError):
            await tankctl.ws_send("ws://mock",[tankctl.build_cmd(21,tag="d",D1=2)],want_tag="d",timeout=.03)
        assert ws.closed
    asyncio.run(run())


def test_cli_cancelled_hold_sends_stop_and_closes(monkeypatch):
    async def run():
        ws=FakeWS()
        async def connect(*_):return ws
        monkeypatch.setattr(tankctl,"ws_connect",connect)
        task=asyncio.create_task(tankctl.drive_timed("ws://mock",1,5000))
        await asyncio.sleep(.02); task.cancel()
        with pytest.raises(asyncio.CancelledError):await task
        assert [x["N"] for x in ws.sent]==[102,100]
        assert ws.closed
    asyncio.run(run())
