using System.Text.RegularExpressions;

namespace Klli.Sensact.Model.Common.Applications
{
    /// <summary>
    /// Photovoltaik-Wechselrichter (Hoymiles HM-xxx), per nRF24 abgefragt (cPvInverter, Board-Feature
    /// "hoymiles"). Sendet keine Kommandos; sein Status (erreichbar/speist ein, AC-Leistung, Tagesertrag,
    /// Temperatur) geht wie bei jeder App ueber CAN und an die Weboberflaeche.
    /// </summary>
    public class PvInverterApplication : SensorApplication
    {
        public PvInverterApplication(ushort ApplicationId, string ApplicationName, string ApplicationDescription, ulong serial, uint pollMsecs)
            : base(ApplicationId, ApplicationName, ApplicationDescription)
        {
            Serial = serial;
            PollMsecs = pollMsecs;
        }

        /// <summary>Seriennummer, hexadezimal gelesen wie bei OpenDTU ("116173409521" -> 0x116173409521).</summary>
        public ulong Serial { get; }
        public uint PollMsecs { get; }

        public override HashSet<EventType> ICanSendTheseEvents() => new HashSet<EventType>();

        public override Regex AppNameRegex => FLOOR_ROOM_Regex("PVINV");

        public override string GenerateCPPConstructor(ModelContainerForCodeGenerator m) =>
            $"sensact::apps::cPvInverter {ApplicationName}(eApplicationID::{ApplicationName}, 0x{Serial:X}ULL, {PollMsecs})";

        public override string GenerateTypescriptConstructor(ModelContainerForCodeGenerator m) => string.Empty;

        public override string CheckAndAddUsedPins(HashSet<string> usedInputPins, HashSet<string> usedOutputPins) => string.Empty;
    }
}
