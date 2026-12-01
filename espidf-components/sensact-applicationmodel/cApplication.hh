#pragma once
#include <inttypes.h>
#include "sensact_commons.hh"
#include "applicationmodel_enums_and_structs.hh"
#include "iSensactContext.hh"

namespace sensact::apps
{


    class cApplication
    {
    public:
        eApplicationID const id;
//Voteil dieser automatisch erzeugten Handler im Vergleich zu einer allgemeinen ProcessCommand-Methode: Die Parameter der commands wurden bereits geparsed
#include <common/commandHandlerDeclarationsVirtual.inc>
        cApplication(eApplicationID id) : id(id)
        {
        }
        // Apps werden zur Laufzeit von der Fabrik angelegt (s. station_config.hh) und ueber den
        // Basiszeiger wieder freigegeben.
        virtual ~cApplication() = default;
        virtual eAppType GetAppType() = 0; //Vorteil davon, dass das als Methode und nicht als Eigenschaft des Objektes gespreichert wird: kein RAM-Verbrauch
        virtual eAppCallResult Setup(iSensactContext* ctx) = 0;
        virtual eAppCallResult Loop(iSensactContext* ctx) = 0;
        /*
        FillStatus fills four 16bit values:
        - Mode (e.g. Auto, Manual, TimerControlled, DayMode, NightMode)
        - CurrentValue (e.g. On=1, Off=0, current position for blinds, current dim level for PWM, current melody for sound)
        - Current Movement (Dim up, Dim down, Up, down)
        - Target (target dim value, target blindsposition)
        */
        virtual eFillStatusResult FillStatus(iSensactContext &ctx, std::array<uint16_t, 4>& buf) = 0;
        // true, solange diese App eine feinere Loop()-Taktung braucht, um fluessig zu wirken
        // (z.B. eine PWM-App waehrend eines Fades). Default false: die meisten Apps sind
        // ereignisgetrieben und brauchen keine schnellere Taktung als der normale Zyklus.
        virtual bool NeedsFastLoop() { return false; }
        // Status einer ANDEREN App: von einer anderen Station (CAN, nur im neuen CAN-ID-Schema) oder
        // von einer App derselben Station. Fuer Apps, die andere beobachten (z. B. cRgbIndicator mit
        // watch). Default: nichts.
        virtual void OnStatusOf(eApplicationID source, const std::array<uint16_t, 4> &status, iSensactContext *ctx) {}
    };
}