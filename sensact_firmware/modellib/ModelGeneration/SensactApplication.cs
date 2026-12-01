
using System.Reflection;
using System.Text;
using System.Text.RegularExpressions;
using System.Xml.Serialization;

namespace Klli.Sensact.Model.Common
{
    public abstract class SensactApplication
    {

        public SensactApplication(ushort ApplicationId, string ApplicationName, string ApplicationDescription="")
        {
            this.ApplicationId = ApplicationId;
            this.ApplicationName = ApplicationName;
            this.ApplicationDescription=ApplicationDescription;
        }

        private const string REGEX_FLOOR_ROOM_SUFFIX = "_(L[0-3]|LX|LS|X[1-3])_(LVNG|KTCH|KLAR|SIMO|JONA|BATH|CORR|TECH|WORK|BEDR|WELL|STO1|PRTY|STRS|UTIL|LEFT|RGHT|BACK|FRON|CARP|GARA|ROOF|XX[1-4])_(.*)$";

        public Regex FLOOR_ROOM_Regex(string prefix)
        {
            return new Regex("^" + prefix + REGEX_FLOOR_ROOM_SUFFIX + "$");
        }
        public ushort ApplicationId { get; private set; }
        public string ApplicationName { get; private set; }

        public string ApplicationDescription { get; private set; }

        public void SetApplicationId_BeCareful(ushort id)
        {
            this.ApplicationId = id;
        }

        [XmlIgnore]
        public abstract Regex AppNameRegex { get; }



        public static SensactApplication MergeInHigherPrioVal(SensactApplication higherPrio, SensactApplication lowerPrio)
        {

            foreach (FieldInfo f in lowerPrio.GetType().GetFields())
            {
                object? lowerPrioVal = f.GetValue(lowerPrio);
                if (f.GetValue(higherPrio) == null && lowerPrioVal != null)
                {
                    f.SetValue(higherPrio, lowerPrioVal);
                }
            }
            return higherPrio;
        }

        public virtual void AddJSONDescriptionToList(IList<object> list)
        {
            return;
        }

        public bool HasValidAppId()
        {
            return this.AppNameRegex.IsMatch(this.ApplicationName);
        }

        public HashSet<Event> IReactOnTheseEvents()
        {
            HashSet<Event> ret = new HashSet<Event>();
            foreach (FieldInfo pi in this.GetType().GetRuntimeFields())
            {
                Type type = pi.FieldType;
                if (type.IsGenericType && type.GetGenericTypeDefinition() == typeof(List<>))
                {
                    Type itemType = type.GetGenericArguments()[0];
                    if (itemType == typeof(Event) && pi.Name.EndsWith("Events"))
                    {
                        var val = pi.GetValue(this);
                        if (val != null)
                        {
                            List<Event>? cmds = val as List<Event>;
                            if(cmds!=null)ret.UnionWith(cmds);
                        }
                    }
                }

            }
            return ret;
        }

        public abstract string CheckAndAddUsedPins(HashSet<string> usedInputPins, HashSet<string> usedOutputPins);

        public HashSet<CommandType> ICanReactOnTheseCommands()
        {

            HashSet<CommandType> ret = new HashSet<CommandType>();
            foreach (MethodInfo m in GetType().GetMethods())
            {
                if (m.GetCustomAttribute<SensactCommandMethod>() == null)
                    continue;
                if (!m.IsOverride())
                    continue;
                ret.Add(MethodInfo2CommandType(m));
            }
            return ret;
        }

        public static string ExtractCmdName(MethodInfo mi)
        {
            return mi.Name.Substring(2, mi.Name.IndexOf("Command") - 2);
        }

        public static CommandType MethodInfo2CommandType(MethodInfo mi)
        {
            string cmdName = ExtractCmdName(mi);
            return (CommandType)Enum.Parse(typeof(CommandType), cmdName);
        }

        /// <summary>
        /// Kommandos, die diese App zur Laufzeit an andere Apps sendet (Ziel, Kommando). Muss zu den
        /// ctx->Send...Command()-Aufrufen der C++-App (sensact-applicationmodel/apps) passen. Der
        /// Generator prueft damit, dass jedes Ziel das Kommando versteht (ICanReactOnTheseCommands).
        /// Ersetzt fuer die heutigen Apps ISendTheseCommands(), das nur Felder "Command..." kennt,
        /// die keine heutige App mehr hat.
        /// </summary>
        public virtual IEnumerable<(ushort Target, CommandType Command)> SentCommands() => [];

        protected static IEnumerable<(ushort Target, CommandType Command)> To(ushort target, params CommandType[] commands) =>
            commands.Select(c => (target, c));

        protected static IEnumerable<(ushort Target, CommandType Command)> To(IEnumerable<ushort> targets, params CommandType[] commands) =>
            targets.SelectMany(t => To(t, commands));

        public HashSet<Command> ISendTheseCommands()
        {
            HashSet<Command> ret = new HashSet<Command>();
            foreach (FieldInfo pi in this.GetType().GetRuntimeFields())
            {
                Type type = pi.FieldType;
                if (type.IsGenericType && type.GetGenericTypeDefinition() == typeof(List<>))
                {
                    Type itemType = type.GetGenericArguments()[0];
                    if (itemType == typeof(Command) && pi.Name.StartsWith("Command"))
                    {
                        var val = pi.GetValue(this);
                        if (val != null)
                        {
                            List<Command>? cmds = val as List<Command>;
                            if(cmds!=null) ret.UnionWith(cmds);
                        }
                    }
                }

            }
            return ret;
        }

        //const uint8_t PUSHB_L1_LVNG_B31_OnPressed_payload1[3] = {1,2,3};

        private string BuildUint8Array(string name, byte[] payload)
        {
            StringBuilder sb = new StringBuilder();
            sb.AppendFormat("const uint8_t {0}[{1}] = {{", name, payload.Length);
            foreach (byte b in payload)
            {
                sb.Append(b + ",");
            }
            sb.Append("};" + Environment.NewLine);
            return sb.ToString();
        }

        protected string CommandInitializer(string collectionName, ICollection<Command> cmds, ModelContainerForCodeGenerator m)
        {
            StringBuilder payloads = new StringBuilder();
            StringBuilder sb = new StringBuilder();
            sb.AppendFormat("const Command {0}{1}_{2}", (cmds == null || cmds.Count == 0) ? "*const " : "", ApplicationName, collectionName);
            if (cmds != null && cmds.Count > 0)
            {
                sb.Append("[" + cmds.Count + "]={");
                int cmdIndex = 0;
                foreach (Command cmd in cmds)
                {
                    sb.Append("{eApplicationID::" + cmd.TargetAppId + ", eCommandType::" + cmd.CommandType + ", ");
                    if (cmd.Payload != null && cmd.Payload.Length > 0)
                    {
                        string nameOfArray = string.Format("{0}_{1}_{2}", ApplicationName, collectionName, cmdIndex);
                        payloads.Append(BuildUint8Array(nameOfArray, cmd.Payload));
                        sb.Append(nameOfArray + ", " + cmd.Payload.Length + "}, ");
                    }
                    else
                    {
                        sb.Append("0, 0, },");
                    }
                    cmdIndex++;

                }

                sb.Append("}");
            }
            else
            {
                sb.Append("=0");
            }
            sb.AppendLine(";");

            payloads.Append(sb);
            return payloads.ToString();
        }

        protected string VectorOfInOutIds(ICollection<ushort> cmds, ModelContainerForCodeGenerator m)
        {
            StringBuilder sb = new StringBuilder();
            sb.Append("{");
            foreach (ushort cmd in cmds)
            {
                sb.Append(Convert.ToString(cmd) + ",");
            }
            sb.Append("}");
            return sb.ToString();
        }

        protected string VectorOfApplicationIds(ICollection<ushort> ids, ModelContainerForCodeGenerator m)
        {
            StringBuilder sb = new StringBuilder();
            sb.Append("{");
            foreach (ushort id in ids)
            {
                sb.Append("eApplicationID::"+m.GetNameFromId(id) + ",");
            }
            sb.Append("}");
            return sb.ToString();
        }


        protected string EventInitializer(string prefix, ICollection<EventType> evts, ModelContainerForCodeGenerator m)
        {
            //eEventType PUSHB_EG_WOZ_G0S0_BusEvent[2] = {eEventType::PRESSED, eEventType::RELEASED, eEventType::END_OF_EVENTS};
            StringBuilder sb = new StringBuilder();
            sb.AppendFormat("eEventType {0}{1}_{2}Events", (evts == null || evts.Count == 0) ? "*" : "", ApplicationName, prefix);
            if (evts != null && evts.Count > 0)
            {
                sb.Append("[" + evts.Count + "]={");
                bool first = true;
                foreach (EventType evt in evts)
                {
                    if (!first)
                    {
                        sb.AppendLine("," + Environment.NewLine);
                    }
                    sb.AppendFormat("fEvent::{0}", evt);
                    first = false;
                }
                sb.Append("}");

            }
            else
            {
                sb.Append("=0");
            }
            sb.AppendLine(";");
            return sb.ToString();
        }

        public abstract HashSet<EventType> ICanSendTheseEvents();

        public abstract string GenerateCPPConstructor(ModelContainerForCodeGenerator m);

        public abstract string GenerateTypescriptConstructor(ModelContainerForCodeGenerator m);

        public virtual string GenerateCommentAboveConstructor(ModelContainerForCodeGenerator m){
            StringBuilder sb = new StringBuilder();
            sb.AppendFormat("// {0} {1} {2}", this.GetType().Name, ApplicationName, ApplicationDescription);
            return sb.ToString();
        }

        [SensactCommandMethod]
        public virtual void OnNOPCommand() { }
        [SensactCommandMethod]
        public virtual void OnRESETCommand() { }
        [SensactCommandMethod]
        public virtual void OnSTART_IAPCommand() { }
        [SensactCommandMethod]
        public virtual void OnSTARTCommand() { }
        [SensactCommandMethod]
        public virtual void OnSTOPCommand() { }
        [SensactCommandMethod]
        public virtual void OnUPCommand(byte forced) { }
        [SensactCommandMethod]
        public virtual void OnDOWNCommand(byte forced) { }
        [SensactCommandMethod]
        public virtual void OnFORWARDCommand() { }
        [SensactCommandMethod]
        public virtual void OnBACKWARDCommand() { }
        [SensactCommandMethod]
        public virtual void OnLEFTCommand() { }
        [SensactCommandMethod]
        public virtual void OnRIGHTCommand() { }
        [SensactCommandMethod]
        public virtual void OnONCommand(uint autoReturnToOffMsecs) { }
        [SensactCommandMethod]
        public virtual void OnON_FILTERCommand(ushort targetApplicationId, uint autoReturnToOffMsecs) { }
        [SensactCommandMethod]
        public virtual void OnOFFCommand(uint autoReturnToOnMsecs) { }
        [SensactCommandMethod]
        public virtual void OnTOGGLECommand() { }
        [SensactCommandMethod]
        public virtual void OnTOGGLE_FILTERCommand(ushort targetApplicationId) { }
        [SensactCommandMethod]
        public virtual void OnTOGGLE_SPECIALCommand() { }
        /// <summary>
        /// Setzt einen generischen, app-spezifisch interpretierten Parameter. Wird nicht
        /// automatisch persistiert -- dafuer s. OnSAVE_PARAMCommand.
        /// </summary>
        /// <param name="paramIndex">welcher Parameter (app-spezifisch nummeriert, beginnend bei 1)</param>
        /// <param name="value">der neue Wert</param>
        [SensactCommandMethod]
        public virtual void OnSET_PARAMCommand(ushort paramIndex, int value) { }
        /// <summary>
        /// Persistiert die zuletzt per SET_PARAM gesetzten Werte dauerhaft (z.B. NVS), getrennt
        /// von SET_PARAM selbst, damit nicht bei jeder Live-Aenderung (z.B. Slider-Drag) geschrieben wird.
        /// </summary>
        [SensactCommandMethod]
        public virtual void OnSAVE_PARAMCommand() { }
        [SensactCommandMethod]
        public virtual void OnSET_HORIZONTAL_TARGETCommand(ushort target) { }
        [SensactCommandMethod]
        public virtual void OnSTEP_HORIZONTALCommand(short step) { }
        [SensactCommandMethod]
        public virtual void OnSET_VERTICAL_TARGETCommand(ushort target) { }
        [SensactCommandMethod]
        public virtual void OnSTEP_VERTICALCommand(short step) { }
        [SensactCommandMethod]
        public virtual void OnSET_LATERAL_TARGETCommand(ushort target) { }
        [SensactCommandMethod]
        public virtual void OnSTEP_LATERALCommand(short step) { }
        [SensactCommandMethod]
        public virtual void OnHEARTBEATCommand(uint sender) { }
        [SensactCommandMethod]
        public virtual void OnSEND_STATUSCommand() { }
        [SensactCommandMethod]
        public virtual void OnSET_RGBWCommand(byte R, byte G, byte B, byte W) { }
        /// <summary>
        /// Param is mp3 song id or well known color or light sequence)
        /// </summary>
        /// <param name="signal"></param>
        [SensactCommandMethod]
        public virtual void OnSET_SIGNALCommand(ushort signal) { }
        /// <summary>
        /// 
        /// </summary>
        /// <param name="payload">just an ubiquitary payload that is used as payload for the PONG</param>
        [SensactCommandMethod]
        public virtual void OnPINGCommand(uint payload) { }
        /// <summary>
        /// Die Station zeigt sich (RGB-LEDs, Status-LED) fuer durationMs (0 = 10 s); geht an die Knoten-App
        /// </summary>
        [SensactCommandMethod]
        public virtual void OnIDENTIFYCommand(uint durationMs) { }
        /// <summary>
        /// Advises the sensact application to "play" a demo of its capabilities
        /// </summary>
        /// <param name="demostep"></param>
        [SensactCommandMethod]
        public virtual void OnDEMOCommand(uint demostep) { }

        [SensactCommandMethod]
        public virtual void OnSET_PWMCommand(uint bitmask, ushort value) { }

    }

    public abstract class SensorApplication : SensactApplication
    {
        public SensorApplication(ushort ApplicationId, string ApplicationName, string ApplicationDescription) : base(ApplicationId, ApplicationName, ApplicationDescription) { }


    }

    public abstract class ActorApplication : SensactApplication
    {
        public ActorApplication(ushort ApplicationId, string ApplicationName, string ApplicationDescription) : base(ApplicationId, ApplicationName, ApplicationDescription) { }
    }

    [AttributeUsage(AttributeTargets.Method, AllowMultiple = false, Inherited = true)]
    public class SensactCommandMethod : Attribute
    {
        // . . .
    }
}
