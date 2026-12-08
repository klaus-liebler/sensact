using System.Xml.Serialization;
using Klli.Sensact.Model.Common.Nodes;

namespace Klli.Sensact.Model.Common
{
    public class Model(string name)
    {       
        public List<Node> Nodes = new List<Node>();
        
        public string Name { get; }=name;

        /// <summary>CAN-ID-Schema, in dem die Stationen SENDEN (Attribut canIds des Hauses): false = altes
        /// Schema (nur Kommandos), true = neues Schema (Kommandos, Status, Events). Empfangen wird immer beides.</summary>
        public bool SendNewCanIds { get; set; }

        /// <summary>Apps mit bridgeCommands="deny" (Hausmodell): Kommandos an sie gehen in keiner Richtung ueber die
        /// UDP-Bruecke (s. Xml/UdpBridgePlan.cs).</summary>
        public HashSet<ushort> BridgeCommandsDenied { get; } = [];

        public const ushort NO_APPLICATION_ID=0xFFFF;
        public const ushort MASTER_APPLICATION_ID=0x0000;
    }
}
