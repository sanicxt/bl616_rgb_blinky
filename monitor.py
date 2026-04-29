import sys
import time

try:
    import serial
except ImportError:
    print("Error: The 'pyserial' module is not installed.")
    print("Please install it using: python3 -m pip install pyserial --break-system-packages")
    sys.exit(1)

def main():
    port = '/dev/ttyUSB0'
    baudrate = 2000000

    if len(sys.argv) > 1:
        port = sys.argv[1]
    if len(sys.argv) > 2:
        baudrate = int(sys.argv[2])

    print(f"Opening serial port {port} at {baudrate} baud...")
    
    try:
        # Initialize serial port
        ser = serial.Serial()
        ser.port = port
        ser.baudrate = baudrate
        ser.timeout = 1
        
        # CRITICAL: Prevent board from resetting/halting
        ser.dtr = False
        ser.rts = False
        
        ser.open()
        
        print("Serial monitor started. Press Ctrl+C to exit.")
        print("-" * 50)
        
        while True:
            data = ser.readline()
            if data:
                try:
                    # Attempt to decode as UTF-8
                    sys.stdout.write(data.decode('utf-8', errors='replace'))
                except Exception:
                    # Fallback if decode fails entirely
                    sys.stdout.write(repr(data))
                sys.stdout.flush()
                
    except serial.SerialException as e:
        print(f"\nSerial Error: {e}")
        print(f"Make sure you have permissions to access {port} (e.g. 'sudo usermod -aG dialout $USER')")
    except KeyboardInterrupt:
        print("\nExiting serial monitor.")
    finally:
        if 'ser' in locals() and ser.is_open:
            ser.close()

if __name__ == "__main__":
    main()
