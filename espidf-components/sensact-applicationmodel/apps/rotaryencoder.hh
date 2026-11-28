#pragma once
#include <rtos/log/log.hpp>
#include <algorithm>
#include "cApplication.hh"
#include "cApplications.hh"

namespace sensact::apps
{
	constexpr uint32_t DEAD_TIME_FOR_TURN_AFTER_PRESS_OR_RELEASE = 200;
	constexpr uint32_t MAX_TIME_BETWEEN_TURNS = 800;
	// Schritt je Rastung an die Lampe (cSinglePWM verdoppelt ihn: 2 x 2048 = 4096 von 65535, also
	// 16 Rastungen von dunkel bis hell). Frueher 4096 -> nur 8 Rastungen, zu grob.
	constexpr uint16_t STEPS_PER_DETENT = 2048;

	/*
	Drehgeber mit Taster an eine dimmbare Lampe:
	- Druecken -> TOGGLE
	- Drehen -> STEP_VERTICAL(Rastungen * targetStepsPerPhyicalStep). Die erste Rastung nach einer
	  Pause > MAX_TIME_BETWEEN_TURNS weckt nur auf (wird nicht gesendet), ebenso wird Drehen kurz
	  (< DEAD_TIME_FOR_TURN_AFTER_PRESS_OR_RELEASE) nach Druecken/Loslassen ignoriert
	  (unbeabsichtigtes Mitdrehen beim Druecken).
	*/
	class cRotaryEncoder2PWM: public cApplication
	{
	private:
		eRotaryEncoder encoder;
		eApplicationID target;
		uint16_t targetStepsPerPhyicalStep;
		bool isPressedOld{false};
		uint16_t lastRotaryValue;
		tms_t lastEdge{0};
		tms_t lastRotary{0};
	public:
		cRotaryEncoder2PWM(eApplicationID const id, eRotaryEncoder encoder, eApplicationID target, uint16_t targetStepsPerPhyicalStep=STEPS_PER_DETENT):cApplication(id), encoder(encoder), target(target), targetStepsPerPhyicalStep(targetStepsPerPhyicalStep){
		}

		eAppType GetAppType() override
		{
			return eAppType::ROTAR;
		}

		eAppCallResult Setup(iSensactContext *ctx) override{
			ctx->GetRotaryEncoderValue(encoder, lastRotaryValue, isPressedOld);
			RTOS_LOG_DEBUG("%s SETUP encoder=%u value=%u pressed=%s", N(), (uint16_t)encoder, lastRotaryValue, isPressedOld?"yes":"no");
			return eAppCallResult::OK;

		}
		eAppCallResult Loop(iSensactContext *ctx) override
		{
			uint16_t currentRotaryValue;
			bool isPressed;
			ctx->GetRotaryEncoderValue(encoder, currentRotaryValue, isPressed);
			tms_t now=ctx->Now();
			if (!isPressedOld && isPressed)
			{
				RTOS_LOG_INFO("%s pressed -> TOGGLE to %s", N(), NID(target));
				ctx->SendTOGGLECommand(target);
				this->lastEdge = now;
			}
			else if(isPressedOld && !isPressed)
			{
				RTOS_LOG_INFO("%s released", N());
				this->lastEdge = now;

			}
			this->isPressedOld = isPressed;

			// Differenz modulo 2^16: ein Ueberlauf des Zaehlers (65535 -> 0) ist eine Rastung
			// vorwaerts, nicht 65535 rueckwaerts.
			const int16_t rotaryChange = (int16_t)(uint16_t)(currentRotaryValue - lastRotaryValue);
			if(rotaryChange!=0){
				if(now - lastRotary < MAX_TIME_BETWEEN_TURNS  && now-lastEdge > DEAD_TIME_FOR_TURN_AFTER_PRESS_OR_RELEASE)
				{
					// in int16 begrenzen -- sonst kippt schnelles Drehen ins Vorzeichen der Gegenrichtung
					const int16_t step = (int16_t)std::clamp<int32_t>((int32_t)rotaryChange * targetStepsPerPhyicalStep, INT16_MIN, INT16_MAX);
					RTOS_LOG_DEBUG("%s sends STEP_VERTICALCommand with rotaryChange %i", N(), rotaryChange);
					ctx->SendSTEP_VERTICALCommand(target, step);
				}
				lastRotary = now;
				lastRotaryValue=currentRotaryValue;
			}
			return eAppCallResult::OK;
		}

		eFillStatusResult FillStatus(iSensactContext &ctx, std::array<uint16_t, 4>& buf) override{
			buf[0]=buf[2]=buf[3]=0;
			buf[1]=lastRotaryValue;
			return eFillStatusResult::OK;
		}
	};
}
