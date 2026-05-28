import argparse
import subprocess
import time
import math
import sys
from pymavlink import mavutil

def main():
    # Set up command-line argument parsing
    parser = argparse.ArgumentParser(description="Simulate an OpenHD Ground Station (Video + MAVLink Telemetry)")
    parser.add_argument("--ip", type=str, default="127.0.0.1",
                        help="Target IP address for streams (use your headset's IP for Quest/Android, or 127.0.0.1 for local PC testing)")
    parser.add_argument("--video-port", type=int, default=5600,
                        help="Target UDP port for the RTP video stream (default: 5600, OpenHD default)")
    parser.add_argument("--telemetry-port", type=int, default=14550,
                        help="Target UDP port for the MAVLink telemetry stream (default: 14550, OpenHD default)")
    parser.add_argument("--video-src", type=str, default="autovideosrc",
                        help="GStreamer video source (e.g., 'autovideosrc' for automatic, 'mfvideosrc' for Windows webcam, 'v4l2src' for Linux webcam)")
    parser.add_argument("--packetizer", type=str, choices=["gst", "raw"], default="gst",
                        help="How SPS/PPS parameter sets are inserted into the RTP stream. "
                             "'gst' (default): SPS/PPS prepended to every IDR keyframe. "
                             "'raw': SPS/PPS re-emitted once per second on a wall-clock timer, "
                             "independent of keyframe cadence. Only use this if you know what you are doing. "
                             "Both modes produce standard RFC 6184 H.264 RTP (payload type 96, mtu 1440).")
    parser.add_argument("--bitrate", type=int, default=8000,
                        help="Encoder bitrate in kbits/s (default: 8000, OpenHD default)")
    parser.add_argument("--keyframe-interval", type=int, default=5,
                        help="Max frames between IDR keyframes (default: 5, OpenHD default)")
    parser.add_argument("--fps", type=int, default=60,
                        help="Target video stream frame rate (default: 60)")

    args = parser.parse_args()

    # use mfvideosrc (webcam) on Windows, autovideosrc elsewhere
    if sys.platform == "win32":
        src_element = "mfvideosrc" if args.video_src == "autovideosrc" else args.video_src
    else:
        src_element = args.video_src

    # config-interval is in seconds; -1 means "at every IDR".
    config_interval = -1 if args.packetizer == "gst" else 1

    # x264enc flags below match OpenHD's sw encoder defaults.
    encoder_stage = (
        f"x264enc tune=zerolatency speed-preset=ultrafast "
        f"bitrate={args.bitrate} key-int-max={args.keyframe_interval} "
        f"sliced-threads=false threads=2"
    )

    # mtu=1440 matches OpenHD's rtp_fragment_size.
    # videorate ensures we output a stable target framerate, adapting the camera stream.
    gst_pipeline = (
        f"gst-launch-1.0 {src_element} ! queue ! videoconvert ! videorate ! "
        f"video/x-raw,format=I420,width=1280,height=720,framerate={args.fps}/1 ! "
        f"tee name=t ! queue ! autovideosink sync=false t. ! queue ! "
        f"{encoder_stage} ! queue ! "
        f"h264parse config-interval={config_interval} ! "
        f"rtph264pay mtu=1440 ! queue ! "
        f"udpsink host={args.ip} port={args.video_port}"
    )

    print("=" * 50)
    print(f"Starting Video Stream to {args.ip}:{args.video_port}")
    print(f"OpenHD packetizer: {args.packetizer}")
    print(f"Pipeline: {gst_pipeline}")
    print("=" * 50)

    try:
        gst_process = subprocess.Popen(gst_pipeline, shell=True)
    except Exception as e:
        print(f"Failed to start GStreamer process: {e}")
        sys.exit(1)

    # start the telemetry connection
    mavlink_url = f"udpout:{args.ip}:{args.telemetry_port}"
    print(f"Starting Telemetry Stream to {mavlink_url}")
    print("Streaming... Press Ctrl+C to stop.\n")

    try:
        connection = mavutil.mavlink_connection(mavlink_url)
        # define a baseline start time before the loop
        start_time = time.time()

        while True:
            # time since script started in milliseconds
            time_boot_ms = int((time.time() - start_time) * 1000)
            current_time = time.time()

            # send heartbeat
            connection.mav.heartbeat_send(
                mavutil.mavlink.MAV_TYPE_QUADROTOR,
                mavutil.mavlink.MAV_AUTOPILOT_ARDUPILOTMEGA,
                128, 0, 0
            )

            # send fake attitude data
            roll = math.sin(current_time) * 0.5
            pitch = math.cos(current_time) * 0.5
            yaw = 0.0

            connection.mav.attitude_send(
                time_boot_ms,
                roll, pitch, yaw,
                0, 0, 0
            )

            time.sleep(0.1) # 10Hz

    except KeyboardInterrupt:
        print("\nCtrl+C pressed. Halting streams...")

    finally:
        # clean up
        print("Terminating GStreamer process...")
        gst_process.terminate()
        gst_process.wait()

if __name__ == "__main__":
    main()
