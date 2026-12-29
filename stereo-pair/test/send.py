import asyncio, sys, pyatv
from pyatv.const import Protocol
from pyatv.conf import AppleTV, ManualService
from ipaddress import IPv4Address
import os
if os.environ.get("ALAC"):   # send ALAC as an iPhone does (uncompressed ALAC frames)
    import pyatv.support.rtsp as R
    from pyatv.protocols.raop.protocols.airplayv1 import AirPlayV1
    for k, v in list(vars(R).items()):
        if isinstance(v, str) and "L16/44100/2" in v:
            setattr(R, k, v.replace("a=rtpmap:96 L16/44100/2\r\n", "a=rtpmap:96 AppleLossless\r\na=fmtp:96 352 0 16 40 10 14 2 255 0 0 44100\r\n")); print("alac sdp")
    orig = AirPlayV1.send_audio_packet
    def alac(pcm):
        n = len(pcm) * 8
        v = (((1 << 20) | 1) << n) | int.from_bytes(pcm, "big")   # tag 1, 16 zero bits, no size, no shift, escape
        v = (v << 3) | 7; bits = 23 + n + 3; pad = -bits % 8
        return (v << pad).to_bytes((bits + pad) // 8, "big")
    async def send(self, transport, header, audio): return await orig(self, transport, header, alac(audio))
    AirPlayV1.send_audio_packet = send
async def main():
    c=AppleTV(IPv4Address("127.0.0.1"),"x"); c.add_service(ManualService("id",Protocol.RAOP,5300,{"et":"0,1","cn":"0,1","tp":"UDP","ss":"16","sr":"44100","ch":"2","vn":"65537","md":"0,1,2","am":"ShairportSync"}))
    a=await pyatv.connect(c,asyncio.get_running_loop())
    await a.audio.set_volume(60)
    t=asyncio.create_task(a.stream.stream_file("/tmp/e2e/n.wav")); await asyncio.sleep(float(sys.argv[1])); t.cancel(); a.close()
asyncio.run(main())
