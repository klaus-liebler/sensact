using System.Xml.Linq;
using Microsoft.Extensions.FileProviders;
using SensactEditor.Services;

// Arbeitet auf einer Kopie von model/ -- die echten Dateien bleiben unberuehrt
// model/ suchen: vom Arbeitsverzeichnis bzw. Programmverzeichnis aufwaerts (Ausgabeverzeichnis kann abweichen)
static string? FindModelDir(string start)
{
	for (var d = new DirectoryInfo(start); d != null; d = d.Parent)
	{
		if (File.Exists(Path.Combine(d.FullName, "model", "catalog.xml"))) return Path.Combine(d.FullName, "model");
		var inFirmware = Path.Combine(d.FullName, "firmware", "sensact_firmware", "model");  // vom Repo-Wurzelverzeichnis aus
		if (File.Exists(Path.Combine(inFirmware, "catalog.xml"))) return inFirmware;
	}
	return null;
}
var source = FindModelDir(Environment.CurrentDirectory) ?? FindModelDir(AppContext.BaseDirectory)
	?? throw new DirectoryNotFoundException("model/catalog.xml nicht gefunden (aus sensact_firmware heraus starten).");
var dir = Path.Combine(Path.GetTempPath(), "sensact_editor_tests", Guid.NewGuid().ToString("N"));
foreach (var f in Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories))
{
	var dest = Path.Combine(dir, Path.GetRelativePath(source, f));
	Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
	File.Copy(f, dest);
}
var cfg = new ConfigurationBuilder().AddInMemoryCollection(new Dictionary<string, string?> { ["ModelDir"] = dir, ["House"] = "Testmodel" }).Build();
var svc = new HouseModelService(cfg, new Env());
int fails = 0;
void Check(bool ok, string what) { Console.WriteLine($"{(ok ? "OK  " : "FAIL")} {what}"); if (!ok) fails++; }

string path = Path.Combine(dir, "Testmodel.xml");
string original = File.ReadAllText(path);

// 1) unveraendert speichern = byte-gleich (Formatierung bleibt)
svc.SetAttribute(svc.AllApps.First(), "description", (string?)svc.AllApps.First().Attribute("description"));
svc.Save();
Check(File.ReadAllText(path) == original, "Speichern ohne inhaltliche Aenderung ist byte-gleich");

// 2) Schema-Typen
Check(svc.Schema.Types.Count == 20, $"20 App-Typen aus dem XSD (gefunden {svc.Schema.Types.Count})");
Check(svc.Schema.Types.ContainsKey("rgbIndicator"), "Signal-App rgbIndicator im Schema");
var blind = svc.Schema.Types["blind"];
Check(blind.Fields.Select(f => f.Name).SequenceEqual(["id", "number", "description", "bridgeCommands", "relay1", "relay2", "relayMode", "upTime", "downTime", "upHalfway"]), "Feldreihenfolge blind");
Check(blind.Fields.First(f => f.Name == "relayMode").Choices.Count == 6, "relayMode als Auswahl mit 6 Werten");
Check(svc.Schema.Types["toggleButton"].Fields.First(f => f.Name == "targets").Kind == FieldKind.AppRefList, "targets = App-Liste");
Check(svc.Schema.Types["toggleButton"].Fields.First(f => f.Name == "input").Direction == IoDirectionHint.Input, "input = Eingang");
Check(svc.Schema.Types["singlePwm"].Fields.First(f => f.Name == "standbyController").Kind == FieldKind.AppRef, "standbyController = App-Verweis");
Check(blind.Doc != null && blind.Doc.Contains("Rollladen"), $"Beschreibung aus XSD-Kommentar: {blind.Doc}");

// 3) Ungueltige Aenderung wird erkannt, Speichern verweigert
var hs = svc.Stations.First();
var btn = HouseModelService.AppsOf(hs).First(a => a.Name == "toggleButton");
string oldInput = (string)btn.Attribute("input")!;
svc.SetAttribute(btn, "input", "IN0.99");
Check(svc.Issues.Any(i => i.Message.Contains("IN0.99")), "Kanal 99 wird gemeldet: " + string.Join(" | ", svc.Issues.Select(i => i.Message)));
try { svc.Save(); Check(false, "Speichern mit Fehler verweigert"); } catch (InvalidOperationException) { Check(true, "Speichern mit Fehler verweigert"); }
svc.SetAttribute(btn, "input", oldInput);
Check(svc.Issues.Count == 0, "nach Korrektur fehlerfrei");

// 4) Kommando-Pruefung aus der Codegenerierung
svc.SetAttribute(btn, "targets", HouseModelService.Id(svc.AllApps.First(a => a.Name == "toggleButton" && a != btn)));
Check(svc.Issues.Any(i => i.Source == "Modell"), "Ziel ohne TOGGLE wird gemeldet: " + string.Join(" | ", svc.Issues.Select(i => i.Message)));
svc.Reload();
hs = svc.Stations.First();

// 5) App hinzufuegen: Nummer neu, Pflichtfelder fehlen -> Fehler; ausgefuellt -> ok, gespeichert
int next = svc.NextFreeNumber;
var app = svc.AddApp(hs, "onOff", "POWIT_X9_XX9_TEST", "Testlampe");
Check((int)app.Attribute("number")! == next, $"neue Nummer {next}");
Check(svc.Issues.Any(), "fehlender Ausgang wird gemeldet");
svc.SetAttribute(app, "output", "OUT0.15");
Check(svc.Issues.Count == 0, "mit Ausgang fehlerfrei: " + string.Join(" | ", svc.Issues.Select(i => i.Message)));
svc.Save();
var saved = XDocument.Load(path);
Check(saved.Descendants("onOff").Any(e => (string?)e.Attribute("id") == "POWIT_X9_XX9_TEST"), "neue App in der Datei");
string text = File.ReadAllText(path);
Check(text.Contains("\n    <onOff id=\"POWIT_X9_XX9_TEST\""), "neue App eingerueckt wie ihre Nachbarn");

// 6) Loeschen: Verweis verhindert, sonst -> reserved
var target = svc.AllApps.First(a => svc.ReferencesTo(HouseModelService.Id(a)).Count > 0);
try { svc.DeleteApp(target); Check(false, "Loeschen trotz Verweis verweigert"); } catch (InvalidOperationException e) { Check(true, "Loeschen trotz Verweis verweigert: " + e.Message); }
var created = svc.AllApps.First(a => HouseModelService.Id(a) == "POWIT_X9_XX9_TEST");
svc.DeleteApp(created);
svc.Save();
saved = XDocument.Load(path);
Check(saved.Root!.Elements("reserved").Any(r => (string?)r.Attribute("id") == "POWIT_X9_XX9_TEST" && (int)r.Attribute("number")! == next), "geloeschte App als reserved mit ihrer Nummer");
Check(svc.NextFreeNumber == next + 1, "Nummer wird nicht wiederverwendet");
try { svc.AddApp(hs, "onOff", "POWIT_X9_XX9_TEST", null); Check(false, "Name einer reservierten App nicht neu vergeben"); } catch (ArgumentException) { Check(true, "Name einer reservierten App nicht neu vergeben"); }

// 7) Einheiten: Dauer und Prozent
svc.Reload();
hs = svc.Stations.First();
var lamp = HouseModelService.AppsOf(hs).First(a => a.Name == "onOff");
Check(svc.Schema.Types["onOff"].Fields.First(f => f.Name == "autoOff").Kind == FieldKind.Duration, "autoOff = Dauer");
Check(svc.Schema.Types["singlePwm"].Fields.First(f => f.Name == "minimalBrightness").Kind == FieldKind.Percent, "minimalBrightness = Prozent");
svc.SetAttribute(lamp, "autoOff", "PT1H30M");
Check(svc.Issues.Count == 0, "PT1H30M gueltig");
Check(AppSchema.DescribeDuration("PT1H30M") == "= 1 h 30 min", "Anzeige 1 h 30 min: " + AppSchema.DescribeDuration("PT1H30M"));
svc.SetAttribute(lamp, "autoOff", "30 Minuten");
Check(svc.Issues.Any(i => i.Message.Contains("autoOff")), "Freitext statt ISO wird gemeldet");
svc.SetAttribute(lamp, "autoOff", "P60D");
Check(svc.Issues.Any(i => i.Message.Contains("autoOff")), "60 Tage (> u32 ms) wird gemeldet: " + string.Join(" | ", svc.Issues.Select(i => i.Message)));
svc.SetAttribute(lamp, "autoOff", "PT30M");
var pwm = svc.AllApps.First(a => a.Name == "singlePwm");
svc.SetAttribute(pwm, "minimalBrightness", "5");
Check(svc.Issues.Count == 0, "5 % gueltig");
svc.SetAttribute(pwm, "minimalBrightness", "120");
Check(svc.Issues.Any(), "120 % wird gemeldet");
svc.Reload();
Check(Klli.Sensact.Model.Xml.Units.PercentToU16("23.047") == 15104 && Klli.Sensact.Model.Xml.Units.U16ToPercent(512) == "0.781", "Prozent <-> u16 exakt");
var blindApp = svc.AllApps.First(a => a.Name == "blind");
svc.SetAttribute(blindApp, "upTime", "PT2.5S");
Check(svc.Issues.Any(i => i.Message.Contains("ganze Sekunden")), "Rollladen-Fahrzeit nur ganze Sekunden");
svc.Reload();

// 8) Umbenennen: Verweise werden mitgezogen, Nummer bleibt
svc.Reload();
var renamed = svc.AllApps.First(a => HouseModelService.Id(a) == "POWIT_X1_XX3_9");
int renamedNumber = (int)renamed.Attribute("number")!;
int changedRefs = svc.RenameApp(renamed, "POWIT_X1_XX3_LAMP");
Check(changedRefs == 2, $"2 Verweise angepasst ({changedRefs})");
Check((int)renamed.Attribute("number")! == renamedNumber, "Nummer bleibt beim Umbenennen");
Check(svc.Issues.Count == 0, "nach Umbenennen fehlerfrei: " + string.Join(" | ", svc.Issues.Select(i => i.Message)));
Check(svc.ReferencesTo("POWIT_X1_XX3_LAMP").Count == 2 && svc.ReferencesTo("POWIT_X1_XX3_9").Count == 0, "Verweise zeigen auf den neuen Namen");
try { svc.RenameApp(renamed, "SOUND_X2_XX2_0"); Check(false, "vergebener Name abgelehnt"); } catch (ArgumentException) { Check(true, "vergebener Name abgelehnt"); }
try { svc.RenameApp(svc.Stations.First(), "SNSCT_NEU"); Check(false, "Station nicht umbenennbar"); } catch (InvalidOperationException) { Check(true, "Station nicht umbenennbar"); }
svc.Reload();

// 9) UDP-Bruecke (modellib UdpBridgePlan, HouseModelChecker): echtes Hausmodell und Fehlerfaelle
{
	var catalog = Klli.Sensact.Model.Xml.Catalog.Load(Path.Combine(dir, "catalog.xml"));
	var importer = new Klli.Sensact.Model.Xml.HouseXmlImporter(catalog);
	var xsd = Path.Combine(dir, "schema", "sensact-house.xsd");
	var house = importer.Import(Path.Combine(dir, "Sattlerstrasse16.xml"), xsd).Model;
	var plan = Klli.Sensact.Model.Xml.UdpBridgePlan.Create(house);
	Check(plan.IsActive && plan.Gateway?.NodeName == "SNSCT_L0", "Sattlerstrasse16: Gateway SNSCT_L0");
	Check(plan.Leaves.Select(l => l.StationObj.NodeName).OrderBy(n => n).SequenceEqual(["SNSCT_NODE_SIDEDOOR", "SNSCT_NODE_TERRASSE"]), "Blaetter Seitentuer und Terrasse");
	var side = plan.Leaves.First(l => l.Station == 2);
	Check(side.SourceApps.SequenceEqual(new ushort[] { 2, 361, 362, 365 }), "Seitentuer darf Status ihrer Apps senden: " + string.Join(",", side.SourceApps));
	Check(side.TargetApps.Count == 0, "Seitentuer schaltet keine fremden Apps");
	Check(plan.DeniedApps.SequenceEqual(new ushort[] { 362 }), "Tueroeffner 362 bridgeCommands=deny");
	Check(side.NodeIndex == house.Nodes.FindIndex(n => n.NodeName == "SNSCT_NODE_SIDEDOOR"), "NodeIndex = Position in der Stationsliste");
	Check(Klli.Sensact.Model.Xml.UdpBridgePlan.HostnameOf("SNSCT_L0") == "snsct-l0", "Gateway-Hostname snsct-l0");
	// gleicher Testvektor wie host_test/tests/test_udp_bridge.cc (StationKeyDerivation)
	var k = Klli.Sensact.Model.Xml.UdpBridgePlan.DeriveStationKey(Enumerable.Range(0, 32).Select(i => (byte)i).ToArray(), 2);
	Check(Convert.ToHexString(k).ToLowerInvariant() == "428113e43654e1945d38261d65d56ec17367dca1c80426000cbe3210584734a4", "K_s wie in der Firmware");
	var keyFile = Path.Combine(dir, "house.key");
	var key1 = Klli.Sensact.Model.Xml.UdpBridgePlan.LoadOrCreateHouseKey(keyFile);
	var key2 = Klli.Sensact.Model.Xml.UdpBridgePlan.LoadOrCreateHouseKey(keyFile);
	Check(key1.Length == 32 && key1.SequenceEqual(key2), "Hausschluessel einmal erzeugt, danach gelesen");

	List<string> Errors(Func<string, string> edit)
	{
		var xml = edit(File.ReadAllText(Path.Combine(dir, "Sattlerstrasse16.xml")));
		var doc = XDocument.Parse(xml, LoadOptions.SetLineInfo);
		return Klli.Sensact.Model.Xml.HouseModelChecker.Check(doc, catalog);
	}
	Check(Errors(x => x).Count == 0, "Sattlerstrasse16 ohne Bruecken-Fehler");
	Check(Errors(x => x.Replace(" udpGateway=\"true\"", "")).Any(e => e.Contains("udpGateway")), "udp-Station ohne Gateway wird gemeldet");
	Check(Errors(x => x.Replace("board=\"SensactUpControl\" messageBus=\"udp\"", "board=\"SensactUpControl\" udpGateway=\"true\"")).Any(e => e.Contains("Mehrere")), "zwei Gateways werden gemeldet");
	Check(Errors(x => x.Replace("id=\"SNSCT_L1_LVNG_UP\" number=\"5\" board=\"SensactUp02\"", "id=\"SNSCT_L1_LVNG_UP\" number=\"5\" board=\"SensactUp02\" messageBus=\"udp\"")).Any(e => e.Contains("ESP32")), "udp auf einer F103-Station wird gemeldet");
	// Kommando ueber die Bruecke an eine gesperrte App: Builder bricht ab
	var doc2 = XDocument.Parse(File.ReadAllText(Path.Combine(dir, "Sattlerstrasse16.xml")).Replace("targets=\"POWIT_L0_CORR_C1 PWM___LS_STRS_W1 PWM___LS_STRS_W2\" />", "targets=\"POWIT_L0_CORR_C1 PWM___LS_STRS_W1 PWM___LS_STRS_W2 POWIT_L1_UTIL_DOOR\" />"));
	var model2 = importer.Import(doc2).Model;
	try { Klli.Sensact.Model.Xml.UdpBridgePlan.Create(model2); Check(false, "Taster auf L0 -> Tueroeffner (deny) abgelehnt"); }
	catch (InvalidOperationException e) { Check(e.Message.Contains("deny"), "Taster auf L0 -> Tueroeffner (deny) abgelehnt: " + e.Message.Split('\n')[1]); }
}

Console.WriteLine(fails == 0 ? "ALLE TESTS OK" : $"{fails} FEHLGESCHLAGEN");
return fails;

sealed class Env : IWebHostEnvironment
{
	public string WebRootPath { get; set; } = "";
	public IFileProvider WebRootFileProvider { get; set; } = new NullFileProvider();
	public string ApplicationName { get; set; } = "test";
	public IFileProvider ContentRootFileProvider { get; set; } = new NullFileProvider();
	public string ContentRootPath { get; set; } = AppContext.BaseDirectory;
	public string EnvironmentName { get; set; } = "Test";
}
