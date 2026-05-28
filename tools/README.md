## gs-simulate.py

Simple OpenHD ground simulator for development purposes. 
The script simply streams the default webcam and fake MAVLink data on UDP ports.

Examples of how to run it:
1. Testing Locally on your PC (Default):
    Sends the default webcam video and telemetry to port 5600 and 14550 locally.
    `python gs-simulate.py`/`uv run gs-simulate.py` etc.

2. Testing with your Android Headset (Networked):
    Sends both streams to your headset's IP address.
    `python gs-simulate.py --ip 192.168.1.50`

3. Using your Windows Webcam and a VR Headset:
    Switches the source to your webcam and targets the headset IP on standard ports.
    `python gs-simulate.py --ip 192.168.1.50 --video-src mfvideosrc`

4. Changing Ports entirely:
    `python gs-simulate.py --ip 192.168.1.50 --video-port 8000 --telemetry-port 14555`

### Parameters

*   `--ip`: Target IP address for streams. Use your headset's IP for Quest/Android, or `127.0.0.1` for local PC testing. (Default: `127.0.0.1`)
*   `--video-port`: Target UDP port for the RTP video stream. (Default: `5600`, OpenHD default)
*   `--telemetry-port`: Target UDP port for the MAVLink telemetry stream. (Default: `14550`, OpenHD default)
*   `--video-src`: GStreamer video source. Examples: `autovideosrc` for automatic, `mfvideosrc` for Windows webcam, `v4l2src` for Linux webcam. (Default: `autovideosrc`)
*   `--packetizer`: How SPS/PPS parameter sets are inserted into the RTP stream. Choices are `gst` (default, prepended to every IDR keyframe, OpenHD default) or `raw` (re-emitted once per second on a timer).
*   `--bitrate`: Encoder bitrate in kbits/s. (Default: `8000`, OpenHD default)
*   `--keyframe-interval`: Max frames between IDR keyframes. (Default: `5`, OpenHD default)

You can also run `python gs-simulate.py --help` at any time to see the parameter list the available configuration flags and default values.
