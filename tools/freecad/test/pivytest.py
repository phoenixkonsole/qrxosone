# pivy (Coin from Python) in QRX OS One 64, without the GUI
import sys, time
t0 = time.time()
def say(t):
    sys.__stdout__.write(t + "\n"); sys.__stdout__.flush()
say("PIVY start")
import pivy
say("PIVY package %s" % pivy.__file__)
from pivy import coin
say("PIVY coin %s %.1f s" % (coin.SoDB.getVersion(), time.time() - t0))
sep = coin.SoSeparator(); sep.addChild(coin.SoCube())
say("PIVY scene children %d" % sep.getNumChildren())
say("PIVYTEST-OK")
