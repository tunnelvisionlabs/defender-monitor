"""Shared external calibration/image peer for helper tests and browser trials."""
import copy
import json
from test_calibrate_monitor import CalibrationDevice, PROFILE
import monitor_usb as usb


class PanelDevice(CalibrationDevice):
    def __init__(self):
        super().__init__()
        self.state.update(camera_revision=1, alignment=-1, selected_saved_revision=1,
                          camera_error=0, storage_error=0, save_blocked=False, operation_pending=False,
                          state="active", applied=True, profile=copy.deepcopy(PROFILE), saved_revision=1)
        self.saved_profile = copy.deepcopy(PROFILE)
        self.frames = 10
        self.reject = None
        self.restart_on_capture = False
        self.pixels = self.make_pixels()

    def inspect_info(self):
        return dict(boot_id=self.state["boot_id"], capture=dict(frames=self.frames, controls_revision=self.state["camera_revision"]))

    def capture(self):
        self.frames += 1
        if self.restart_on_capture:
            self.state["boot_id"] = "ff" * 16
        source = self.frames * 100000
        return dict(boot_id=self.state["boot_id"], sequence=self.frames, source_us=source, delivered_us=source+100,
                    transfer_started_us=source+1000, camera_revision=self.state["camera_revision"], width=320,
                    height=240, format="rgb565-msb", bytes=usb.IMAGE_BYTES, coordinates="native-sensor"), self.pixels

    def handle(self, operation, payload):
        if operation > usb.CAL_STATUS and operation < usb.CAL_SAVED:
            request = json.loads(payload)
            if (request["expected_boot_id"] != self.state["boot_id"] or request["expected_revision"] != self.state["revision"] or
                    (operation == usb.CAL_SAVE and request["expected_saved_revision"] != self.state["saved_revision"])):
                return dict(copy.deepcopy(self.state), accepted=False, reason="stale_request")
            if operation == self.reject:
                return dict(copy.deepcopy(self.state), accepted=False, reason="invalid_segment_geometry")
            if operation in (usb.CAL_APPLY, usb.CAL_CAMERA):
                self.state["camera_revision"] += 1
        return super().handle(operation, payload)

    @staticmethod
    def make_pixels():
        # Deliberately fictional panel: native positions become OFF left-to-right
        # only through the production USB-down reflection. No private captures.
        pixels = bytearray(b"\x08\x82" * (320 * 240))
        def box(x, y, w, h, color):
            for row in range(y, y+h):
                pixels[(row*320+x)*2:(row*320+x+w)*2] = color * w
        bars = [(5,3,20,4),(2,7,4,15),(2,27,4,16),(5,43,20,4),(24,27,4,16),(24,7,4,15),(5,23,20,4)]
        for i, x in enumerate((220,170,120)):
            for bar in ((0,1,2,3,4,5) if i == 0 else (0,5,4,6)):
                dx,dy,w,h = bars[bar]; box(x+dx,40+dy,w,h,b"\xf8\x00")
        box(220,140,12,12,b"\x39\xc7"); box(120,140,12,12,b"\x07\xe0")
        return bytes(pixels)
