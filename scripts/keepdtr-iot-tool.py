#!/usr/bin/env python3
# Run Bouffalo's bflb_iot_tool with DTR held high and RTS low.
# The Pico UART bridge stops forwarding data on its UART0 port while DTR is
# low; the tool's reset/power toggling (setDTR/setRTS) would otherwise
# silence the sync burst. Arguments are passed through to bflb_iot_tool.
import os, sys
import serial.serialposix as sp
_dtr, _rts = sp.Serial._update_dtr_state, sp.Serial._update_rts_state
def keep_dtr(self):
    self._dtr_state = True
    _dtr(self)
def keep_rts(self):
    self._rts_state = False
    _rts(self)
sp.Serial._update_dtr_state, sp.Serial._update_rts_state = keep_dtr, keep_rts
import bflb_iot_tool
sys.path.insert(0, os.path.dirname(bflb_iot_tool.__file__))
from core import bflb_iot_tool as tool
tool.run(sys.argv[1:])
