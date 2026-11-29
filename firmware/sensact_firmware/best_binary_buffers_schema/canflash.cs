// ws-protocol-Schema fuer den 'canflash'-Namespace: eine ESP32-Station flasht als Gateway ueber den
// CAN-Bus die Firmware einer sensactUp-Station (STM32F103), s. main/node_canflasher.hh und
// ../sensact_firmware_f103/boot/boot_sender.hpp. Das Paket (build/<preset>/sensact_f103.bin) laedt die
// Web-UI vorher ueber POST /files/... ins LittleFS; RequestFlash nennt die Datei.
using BestBinaryBuffers;

namespace canflash;

/// Zustand des Sende-Automaten (boot_sender.hpp, SendState).
[BinaryType]
public enum FlashState : byte
{
	IDLE = 0,
	WAIT_HELLO = 1,
	PROBE = 2,
	HOLD = 3,
	BEGIN = 4,
	DATA = 5,
	END = 6,
	START = 7,
	DONE = 8,
	FAILED = 9,
}

/// Uebertragung starten. Path: Datei im LittleFS ("/spiffs/canflash.bin"). UseStation=false: an die Station
/// aus dem Paketkopf; sonst an Station (255 = Station ohne gueltige Firmware, die sich als 255 meldet).
/// Force: auch uebertragen, wenn die Station dieses Paket schon hat.
[BinaryMessage(MessageKind.Request)]
public class RequestFlash
{
	[BinaryMaxEncodedByteLength(63)] public string Path;
	public bool UseStation;
	public byte Station;
	public bool Force;
}

/// Accepted=false: Message sagt warum (Paket ungueltig, Datei fehlt, schon eine Uebertragung im Gange).
[BinaryMessage(MessageKind.Response)]
public class ResponseFlash
{
	public bool Accepted;
	[BinaryMaxEncodedByteLength(111)] public string Message;
}

[BinaryMessage(MessageKind.Request)]
public class RequestCancel
{
}

[BinaryMessage(MessageKind.Request)]
public class RequestStatus
{
}

/// Antwort auf RequestStatus und RequestCancel.
[BinaryMessage(MessageKind.Response)]
public class ResponseStatus
{
	public FlashState State;
	public byte Station;
	[BinaryMaxEncodedByteLength(31)] public string PackageName;
	public byte PackageStation;
	public uint Size;
	public uint Done;
	public uint Crc;
	public bool UpToDate;
	[BinaryMaxEncodedByteLength(111)] public string Error;
}

/// Push bei jedem Zustandswechsel und waehrend DATA hoechstens alle 300 ms; Felder wie ResponseStatus.
[BinaryMessage(MessageKind.Event)]
public class NotifyStatus
{
	public FlashState State;
	public byte Station;
	[BinaryMaxEncodedByteLength(31)] public string PackageName;
	public byte PackageStation;
	public uint Size;
	public uint Done;
	public uint Crc;
	public bool UpToDate;
	[BinaryMaxEncodedByteLength(111)] public string Error;
}
