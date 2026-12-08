using System.Security.Cryptography;
using System.Text;
using Klli.Sensact.Model.Common;
using Klli.Sensact.Model.Common.Applications;

namespace Klli.Sensact.Model.Xml;

/// <summary>
/// CAN&lt;-&gt;UDP-Bruecke (s. docs/konzepte/04-kommunikation.md): welche Station Gateway ist, welche
/// Stationen ueber UDP angebunden sind (Blaetter) und was jedes Blatt ueber die Bruecke senden darf.
/// Aus dem Hausmodell abgeleitet (Attribute messageBus, udpGateway, bridgeCommands); der Builder
/// schreibt das in die Stationskonfiguration (StationConfigWriter), die Firmware prueft danach jeden
/// Frame (sensact-middleware/udp_bridge_protocol.hh, AllowedFromLeaf/AllowedToLeaf).
/// </summary>
public sealed class UdpBridgePlan
{
	public const ushort DefaultPort = 47110;
	public const int KeyLength = 32;

	/// <param name="Station">Stationsnummer (Nummer der Node-App)</param>
	/// <param name="NodeIndex">eNodeID der Station (Position in der Stationsliste; Node-Events)</param>
	/// <param name="SourceApps">Node-App und alle Apps des Blattes: deren Status/Events/Quittungen darf es senden</param>
	/// <param name="TargetApps">Apps anderer Stationen, die eine App des Blattes als Ziel nennt: an die darf es Kommandos senden (ohne bridgeCommands="deny")</param>
	public sealed record Leaf(XmlStation StationObj, ushort Station, byte NodeIndex, IReadOnlyList<ushort> SourceApps, IReadOnlyList<ushort> TargetApps);

	public XmlStation? Gateway { get; }
	public IReadOnlyList<Leaf> Leaves { get; }
	/// <summary>Apps mit bridgeCommands="deny", sortiert</summary>
	public IReadOnlyList<ushort> DeniedApps { get; }

	public bool IsActive => Gateway != null && Leaves.Count > 0;

	private UdpBridgePlan(XmlStation? gateway, IReadOnlyList<Leaf> leaves, IReadOnlyList<ushort> denied)
	{
		Gateway = gateway;
		Leaves = leaves;
		DeniedApps = denied;
	}

	/// <summary>Gateway-Hostname, unter dem die Blaetter das Gateway suchen (DNS, dann mDNS)</summary>
	public static string HostnameOf(string nodeId)
	{
		var n = nodeId.ToUpperInvariant();
		if (n.StartsWith("SNSCT_")) n = n[6..];
		if (n.StartsWith("NODE_")) n = n[5..];
		return "snsct-" + n.ToLowerInvariant().Replace('_', '-');
	}

	/// <summary>Alle Ziel-Apps einer App (beide Beschreibungen der gesendeten Kommandos)</summary>
	public static IEnumerable<ushort> TargetsOf(SensactApplication app) =>
		app.SentCommands().Select(c => c.Target)
			.Concat(app.ISendTheseCommands().Select(c => c.TargetAppId))
			.Where(t => t != Common.Model.NO_APPLICATION_ID && t != Common.Model.MASTER_APPLICATION_ID)
			.Distinct();

	/// <summary>
	/// Leitet den Plan ab und prueft ihn. Fehler (z. B. ein Kommando ueber die Bruecke an eine App mit
	/// bridgeCommands="deny", das dann nie ankaeme) werfen eine InvalidOperationException mit allen Meldungen.
	/// Die Pruefungen der Attribute selbst (genau ein Gateway usw.) macht HouseModelChecker.
	/// </summary>
	public static UdpBridgePlan Create(Common.Model model)
	{
		var stations = model.Nodes.OfType<XmlStation>().ToList();
		var gateway = stations.FirstOrDefault(s => s.UdpGateway);
		var denied = model.BridgeCommandsDenied.OrderBy(x => x).ToList();
		var udp = stations.Where(s => s.MessageBus == "udp").ToList();
		var stationOfApp = new Dictionary<ushort, XmlStation>();
		foreach (var s in stations)
		{
			stationOfApp[s.NodeId] = s;
			foreach (var a in s.Applications) stationOfApp[a.ApplicationId] = s;
		}
		bool OverBridge(XmlStation from, XmlStation to) => from != to && (from.MessageBus == "udp" || to.MessageBus == "udp");

		var errors = new List<string>();
		if (udp.Count > 0 && gateway == null)
		{
			errors.Add($"Stationen mit messageBus=\"udp\" ({string.Join(", ", udp.Select(s => s.NodeName))}), aber kein udpGateway.");
		}
		// Ein Kommando ueber die Bruecke an eine gesperrte App kaeme nie an -- lieber beim Bauen melden
		foreach (var s in stations)
		{
			foreach (var a in s.Applications)
			{
				foreach (var t in TargetsOf(a))
				{
					if (model.BridgeCommandsDenied.Contains(t) && stationOfApp.TryGetValue(t, out var ts) && OverBridge(s, ts))
					{
						errors.Add($"{a.ApplicationName} ({s.NodeName}) schaltet App {t} ({ts.NodeName}) ueber die UDP-Bruecke, die hat aber bridgeCommands=\"deny\".");
					}
				}
			}
		}
		if (errors.Count > 0)
		{
			throw new InvalidOperationException("UDP-Bruecke im Hausmodell " + model.Name + ":\n" + string.Join('\n', errors));
		}

		var leaves = new List<Leaf>();
		foreach (var s in udp)
		{
			int nodeIndex = model.Nodes.IndexOf(s);
			var source = new SortedSet<ushort> { s.NodeId };
			foreach (var a in s.Applications) source.Add(a.ApplicationId);
			var targets = new SortedSet<ushort>(s.Applications.SelectMany(TargetsOf)
				.Where(t => !source.Contains(t) && !model.BridgeCommandsDenied.Contains(t)));
			leaves.Add(new Leaf(s, s.NodeId, (byte)nodeIndex, source.ToList(), targets.ToList()));
		}
		return new UdpBridgePlan(gateway, leaves, denied);
	}

	/// <summary>K_s = HMAC-SHA256(Hausschluessel, "sensact-udp" || Station als u16 little endian) -- gleich
	/// DeriveStationKey in sensact-middleware/udp_bridge_protocol.hh.</summary>
	public static byte[] DeriveStationKey(byte[] houseKey, ushort station)
	{
		if (houseKey.Length != KeyLength) throw new ArgumentException($"Hausschluessel muss {KeyLength} Byte haben.", nameof(houseKey));
		var msg = Encoding.ASCII.GetBytes("sensact-udp").Concat(new[] { (byte)station, (byte)(station >> 8) }).ToArray();
		return HMACSHA256.HashData(houseKey, msg);
	}

	/// <summary>
	/// Liest den Hausschluessel (64 Hex-Zeichen) aus <paramref name="path"/>; fehlt die Datei, wird einmalig
	/// ein zufaelliger erzeugt. Die Datei liegt bei den anderen Geheimnissen (Certificates.CertsDir), nie im Repo.
	/// </summary>
	public static byte[] LoadOrCreateHouseKey(string path, Action<string>? log = null)
	{
		if (!File.Exists(path))
		{
			Directory.CreateDirectory(Path.GetDirectoryName(path)!);
			var key = RandomNumberGenerator.GetBytes(KeyLength);
			// CreateNew: nie einen vorhandenen Schluessel ueberschreiben (Wettlauf zweier Builder)
			using (var fs = new FileStream(path, FileMode.CreateNew, FileAccess.Write))
			using (var w = new StreamWriter(fs, new UTF8Encoding(false)))
			{
				w.Write(Convert.ToHexString(key).ToLowerInvariant());
			}
			log?.Invoke($"Neuer Hausschluessel der UDP-Bruecke angelegt: {path}");
		}
		var hex = File.ReadAllText(path).Trim();
		var bytes = Convert.FromHexString(hex);
		if (bytes.Length != KeyLength) throw new InvalidOperationException($"{path}: Hausschluessel muss {KeyLength} Byte (64 Hex-Zeichen) haben.");
		return bytes;
	}
}
