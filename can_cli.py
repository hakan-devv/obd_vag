import sys
import time

import serial

BAUD = 115200
COMMAND_TIMEOUT = 8.0


def open_port(port):
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = BAUD
    ser.timeout = 0.2
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def send(ser, command, timeout=COMMAND_TIMEOUT, expected=None):
    data = (command + "\n").encode("ascii")
    ser.reset_input_buffer()
    ser.write(data)
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        line = ser.readline().decode("ascii", errors="replace").strip()
        if line == "OK" or line.startswith("OK ") or line.startswith("ERR "):
            if expected is None or line in expected or line.startswith("ERR "):
                return line
        elif line:
            print(line)
    raise TimeoutError(f"{command}: kopruden yanit alinamadi")


def enter_manual(ser, timeout=25.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        status = send(ser, "M 1", 2.0, {"OK PENDING"})
        if status != "OK PENDING":
            print(f"Manuel mod istegi basarisiz: {status}")
            return False
        poll_end = min(end, time.monotonic() + 8.0)
        while time.monotonic() < poll_end:
            status = send(ser, "M ?", 2.0,
                          {"OK MANUAL", "OK PENDING", "OK RELEASING", "OK AUTO"})
            if status == "OK MANUAL":
                return True
            if status == "OK AUTO":
                break
            if status not in ("OK PENDING", "OK RELEASING"):
                print(f"Manuel mod durumu alinamadi: {status}")
                return False
            time.sleep(0.3)
        time.sleep(1.0)
    print("Manuel moda gecilemedi: dogrulanmis CAN baglantisini kontrol edin.")
    return False


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM14"
    try:
        ser = open_port(port)
    except serial.SerialException as exc:
        print(f"Port acilamadi: {exc}")
        return 1

    result = 0
    try:
        time.sleep(2.0)
        print(f"Baglandi: {port} @ {BAUD}; manuel mod bekleniyor...")
        if not enter_manual(ser):
            result = 1
        else:
            print("MANUAL aktif. S <ID_HEX> <DLC_HEX> <BYTE_HEX...> | B <250|500> | M ? | Q")
            print("Ornek: S 7E0 08 02 01 0C")
            while True:
                try:
                    cmd = input("> ").strip()
                except EOFError:
                    print()
                    break
                if not cmd:
                    continue
                if cmd.upper() in ("Q", "QUIT", "EXIT"):
                    break
                try:
                    status = send(ser, cmd)
                except UnicodeEncodeError:
                    print("Komut yalnizca ASCII karakterler icermeli.")
                    continue
                if status == "ERR NOT_MANUAL":
                    print("Manuel mod sona erdi; tekrar deneniyor.")
                    if not enter_manual(ser, 10.0):
                        result = 1
                        break
                    status = send(ser, cmd)
                print(status)
    except KeyboardInterrupt:
        print("\nCikiliyor.")
    except (serial.SerialException, TimeoutError) as exc:
        print(f"HATA: {exc}")
        result = 1
    finally:
        try:
            status = send(ser, "M 0", COMMAND_TIMEOUT, {"OK AUTO"})
            if status != "OK AUTO":
                print(f"UYARI: otomatik moda donus onaylanmadi ({status})")
                result = 1
            else:
                print("Otomatik moda donuldu.")
        except (serial.SerialException, TimeoutError, KeyboardInterrupt) as exc:
            print(f"UYARI: otomatik moda donus onaylanmadi ({exc})")
            result = 1
        finally:
            ser.close()
    return result


if __name__ == "__main__":
    sys.exit(main())
