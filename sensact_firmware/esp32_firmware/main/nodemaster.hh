#pragma once
#include <rtos/log/log.hpp>
#include <sensact_commons.hh>
#include "busmaster.hh"
#include "stdint.h"
#include <stdbool.h>
#include <stdio.h>
#include "sdkconfig.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <chrono>
#include <vector>

#include <hal.hh>
#include <animation_pattern.hh>
#include "node_applicationhost.hh"
#include "node_gatewayhost.hh"
#include "node_iohost.hh"
#include "interfaces.hh"
#include "model_node.hh"
#include "webmanager_interfaces.hh"
#include "webmanager_base.hh"
#include "wsprotocol_cpp/ws_protocol.hh"
#include "messagecodes.hh"
#include "udp_bridge.hh"


#include <algorithm>
#include <iterator>
#include <atomic>
#include <map>


#define TAG "NODEMSTR"

/**
 * @brief
 * Nodemaster ist die höchste Instanz. Weiß nichts von Apps
 * Nodemaster kennt die Busmaster (Bus-Zugriff läuft nicht bzw nicht direkt über die HAL, aber die Busmaster selbst können natürlich die HAL nutzen)
 * Nodemaster kennt die Hosts (einer dieser Hosts ist der ApplicationHost, in dem die SensactApps laufen)
 * Nodemaster macht den großen Zyklus "HAL_Before" -->Empfang aller CAN-Nachrichten und Angebot an alle Hosts-->Verarbeitung in allen Hosts -->"HAL_After"
 * Nodemaster kann ausgehende CAN-Nachrichten an alle Hosts spiegeln.
 * Nodemaster abstrahiert alle pyhsischen Inputs und Outputs auf 16bit-Index mit 16bit-Wert
 * 
 */

//TODO:
//- CAN-artige Nachrichten können auch vom Webinterface, von der Fernbedienung und vom Fingerprint-Sensor kommen
//NAchrichten können also von unterschiedlichen Quellen stammen, die 
//möglichst gleich verwaltet werden sollen
//while(source->HasMessage(&temp_message))
//eine Message hat ProcessingInstruction: ForceLocal (kein Versand), ForceCanBus (Versand auf den CAN-Bus), Auto (Prüft, ob die Nachricht lokal jemanden interessiert. Wenn ja: Kein Weiterversand, Wenn nein: Weiterleitung auf den CAN-Bus)

namespace sensact
{
	constexpr size_t STATUS_MESSAGE_BUFLEN{256};

	// Status-LEDs sollen nach Power-On/Statuswechsel nur eine begrenzte Zeit leuchten und dann
	// komplett ausgehen (s. led::IAnimatableLED::AnimatePixel -- die Deadline wird nur bei einem
	// tatsaechlichen Pattern-Wechsel neu gestellt, ein wiederholter Aufruf mit demselben Pattern
	// wie hier bei jedem Tick in CheckAndLogHealth() verlaengert sie NICHT).
	constexpr tms_t STATUS_LED_DEFAULT_AUTO_OFF_MS{5 * 60 * 1000};

	led::BlinkPattern SLOW(CRGB::Black, 1000, CRGB::Orange, 200);
	led::BlinkPattern FAST(CRGB::Black, 200, CRGB::Red, 200);
	led::BlinkPattern FLASH(CRGB::Black, 3000, CRGB::Green, 20);
	class cNodemaster : public iHostContext, public webmanager::iWebmanagerPlugin
	{
	private:
		sensact::hal::iHAL *const hal;
		std::vector<AbstractBusmaster *> *busmasters;
		aCANMessageBuilderParser *canMBP;
		std::vector<iHost *> hosts;
		iHost *currentHost{nullptr};
		tms_t currentNow{0}; // das "jetzt" soll bei einem Aufruf konstant gehalten werden
		char statusMessageBuffer[STATUS_MESSAGE_BUFLEN]{0};
		// true = Ein-/Ausgaenge werden manuell von der Nodemaster-Webseite gesteuert: Hosts (und damit
		// alle Sensact-Apps) laufen nicht, empfangene CAN-Nachrichten werden verworfen. Bewusst nicht
		// persistiert -- nach einem Reboot steuern immer die Apps.
		std::atomic<bool> manualMode{false};
		// Letzter von den Hosts gewuenschter Wert je Output. Wird beim Zurueckschalten in den App-Modus
		// einmal auf die Hardware geschrieben, damit nicht manuell gesetzte Werte haengen bleiben (viele
		// Apps schreiben nur bei Aenderungen). Nur im NodemasterTask benutzt.
		std::map<u16, u16> appOutputShadow;
		// UDP-Bruecke (udp_bridge.hh), nullptr ohne. Blatt: Nachrichtenbus ist die Bruecke statt CAN.
		// Gateway: CAN-Empfang und eigene Nachrichten gehen zusaetzlich an die Blaetter, deren Frames auf
		// den CAN-Bus und an die lokalen Hosts.
		cUdpBridge *udpBridge{nullptr};

		// Ein Frame auf den Nachrichtenbus der Station (CAN, beim Blatt die UDP-Bruecke; beim Gateway beides)
		ErrorCode SendOnMessageBus(CANMessage &m)
		{
			if (udpBridge && udpBridge->IsLeaf())
			{
				return udpBridge->Enqueue(m) ? ErrorCode::OK : ErrorCode::QUEUE_OVERLOAD;
			}
			if (udpBridge)
			{
				udpBridge->Enqueue(m);
			}
			return hal->TrySendCanMessage(m);
		}

		void ReplayAppOutputs()
		{
			for (auto &[id, value] : appOutputShadow)
			{
				u16 busmasterIndex = id >> 14;
				if (busmasterIndex < busmasters->size())
					busmasters->at(busmasterIndex)->SetOutput(id & 0x3FFF, value);
			}
		}

		ErrorCode PublishNodeEvent(tms_t now, eNodeID sourceNode, eNodeEventType event, uint8_t *payload, uint8_t payloadLength)
		{
			CANMessage m;
			ErrorCode err = canMBP->BuildNodeEventMessage((u8)sourceNode, (u8)event, payload, payloadLength, m);
			if (err != ErrorCode::OK)
			{
				return err;
			}
			return SendOnMessageBus(m);
		}

		void LogCpuLoadStats(){
#if !(CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS && CONFIG_FREERTOS_USE_TRACE_FACILITY && CONFIG_FREERTOS_USE_STATS_FORMATTING_FUNCTIONS)
			// vTaskGetRunTimeStats() existiert nur mit diesen drei FreeRTOS-Optionen (s.
			// sdkconfig.defaults). Ohne sie: nichts loggen statt nicht linken.
			return;
#else
			// vTaskGetRunTimeStats() ist selbst nicht ganz billig (iteriert alle Tasks, mehrere
			// snprintf-Aufrufe) -- deshalb hart auf alle 30s gedrosselt statt bei jedem 100ms-Tick.
			static tms_t lastCpuStatsLog{0};
			if(currentNow - lastCpuStatsLog < 30000){
				return;
			}
			lastCpuStatsLog = currentNow;
			static char cpuStatsBuffer[2048];
			vTaskGetRunTimeStats(cpuStatsBuffer);
			RTOS_LOG_INFO("CPU load per task (name\truntime\t%%):\n%s", cpuStatsBuffer);
#endif
		}

		ErrorCode CheckAndLogHealth(){
			LogCpuLoadStats();
			bool atLeastHealthWarning{false};
			bool healthError{false};
			static bool previousWifiState{false};
			//Temperatur
			float temperatureCelcius;
			hal->GetBoardTemperature(temperatureCelcius);
			if(temperatureCelcius>70){
				LOGGER::Journal(messagecodes::C::BOARD_HOT, temperatureCelcius);
				healthError=true;				
			}
			else if(temperatureCelcius>60){
				LOGGER::Journal(messagecodes::C::BOARD_WARM, temperatureCelcius);
				atLeastHealthWarning=true;
			}
			//CAN-Nachrichten
			{
				uint16_t txErrors{0};
				uint16_t rxErrors{0};
				uint32_t busErrors{0};
				if (hal->GetCanDiagnostics(txErrors, rxErrors, busErrors) == ErrorCode::OK)
				{
					if(txErrors>0){
						LOGGER::Journal(messagecodes::C::CAN_TX_ERROR_COUNTER, txErrors);
						atLeastHealthWarning=true;
					}
					if(rxErrors>0){
						LOGGER::Journal(messagecodes::C::CAN_RX_ERROR_COUNTER, rxErrors);
						atLeastHealthWarning=true;
					}
					if(busErrors>0){
						LOGGER::Journal(messagecodes::C::CAN_BUS_ERROR, busErrors);
						healthError=true;
					}
				}
			}
			//Netzwerk (WLAN- oder Ethernet-only-Webmanager, s. main.cc -- funktioniert mit
			//beiden ueber die gemeinsame Basisklasse)
			webmanager::aWebmanagerBase* wm= webmanager::aWebmanagerBase::GetActiveInstance();
			bool state= wm->IsNetworkUp();
			if(state!=previousWifiState){
				if(state){
					LOGGER::Journal(messagecodes::C::WIFI_CONNECTED, (uint32_t)state);
				}else{
					LOGGER::Journal(messagecodes::C::WIFI_NOT_CONNECTED, (uint32_t)state);
				}
				previousWifiState=state;
			}
			if(!state){
				atLeastHealthWarning=true;
			}
			static bool previousHasRealtime{false};
			bool hasRealtime=wm->HasRealtime();
			if(previousHasRealtime!=hasRealtime){
				LOGGER::Journal(messagecodes::C::GOT_REALTIME, esp_timer_get_time()/1000);
				previousHasRealtime=hasRealtime;
			}
			if(healthError){
				hal->SetInfoLed(&sensact::FAST, STATUS_LED_DEFAULT_AUTO_OFF_MS);
			}else if(atLeastHealthWarning){
				hal->SetInfoLed(&sensact::SLOW, STATUS_LED_DEFAULT_AUTO_OFF_MS);
			}else{
				hal->SetInfoLed(&sensact::FLASH, STATUS_LED_DEFAULT_AUTO_OFF_MS);
			}

			return healthError?ErrorCode::HEALTH_ERROR:atLeastHealthWarning?ErrorCode::HEALTH_WARNING:ErrorCode::OK;
		}

		void task()
		{
			TickType_t xLastWakeTime = xTaskGetTickCount();
			// War 100ms. Gesenkt auf 20ms, jetzt vertretbar, weil cApplicationHost::Loop() seit der
			// Bucket-Rotation (s. dort, LOOP_BUCKET_COUNT=5) pro Tick nur noch ~20% der Apps plus
			// die gerade aktiv veraendernden (NeedsFastLoop()==true, z.B. PWM waehrend eines Fades)
			// tatsaechlich aufruft -- "kalte" Apps behalten dieselbe max. 100ms-Taktung wie zuvor,
			// waehrend PWM-Fades jetzt alle 20ms statt alle 100ms einen Schritt machen.
			const TickType_t xFrequency = pdMS_TO_TICKS(20);
			
			switch (auto reason = esp_reset_reason())
            {
            case ESP_RST_POWERON:
                RTOS_LOG_INFO("Reset Reason is RESET %d. MessageLog Memory is reset", reason);
				webmanager::JournalPlugin::GetSingleton()->ResetJournal();
                break;
            case ESP_RST_EXT:
            case ESP_RST_SW:
                RTOS_LOG_INFO("Reset Reason is EXT/SW %d. MessageLogEntry is added", reason);
                LOGGER::Journal(messagecodes::C::SW, reason);
                break;
            case ESP_RST_PANIC:
                RTOS_LOG_INFO("Reset Reason is PANIC %d. MessageLogEntry is added", reason);
                LOGGER::Journal(messagecodes::C::PANIC, reason);
                break;
            case ESP_RST_BROWNOUT:
                RTOS_LOG_INFO("Reset Reason is BROWNOUT %d. MessageLogEntry is added", reason);
                LOGGER::Journal(messagecodes::C::BROWNOUT, reason);
                break;
            case ESP_RST_TASK_WDT:
            case ESP_RST_INT_WDT:
                RTOS_LOG_INFO("Reset Reason is WATCHDOG %d. MessageLogEntry is added", reason);
                LOGGER::Journal(messagecodes::C::WATCHDOG, 0);
                break;
            default:
                RTOS_LOG_INFO("Reset Reason is %d. MessageLog Memory is reset", reason);
                webmanager::JournalPlugin::GetSingleton()->ResetJournal();
                break;
            }



			bool wasManual{false};
			while (true)
			{
				currentNow = hal->GetMillisS64();
				bool manual = manualMode.load();
				if (wasManual && !manual)
				{
					RTOS_LOG_INFO("Switching back to app mode, restoring %u app outputs", (unsigned)appOutputShadow.size());
					ReplayAppOutputs();
				}
				wasManual = manual;
				RTOS_LOG_DEBUG("Before Apploop");
				hal->BeforeAppLoop();
				CANMessage message;
				while (hal->TryReceiveCanMessage(message) == ErrorCode::OK)
				{
					// Gateway: alles vom CAN-Bus auch an die Blaetter (Filter in der Bruecke), auch im Handbetrieb
					if (udpBridge && udpBridge->IsGateway()) udpBridge->Enqueue(message);
					if (manual) continue;
					for (auto &rr : hosts)
					{
						this->currentHost = rr;
						rr->OfferMessage(*this, message);
					}
				}
				// UDP-Bruecke: gepruefte Frames der Gegenstellen wie CAN-Empfang behandeln; das Gateway gibt
				// sie zusaetzlich auf den CAN-Bus (an die anderen Blaetter verteilt die Bruecke selbst)
				while (udpBridge && udpBridge->TryReceive(message))
				{
					if (udpBridge->IsGateway())
					{
						ErrorCode err = hal->TrySendCanMessage(message);
						if (err != ErrorCode::OK)
						{
							RTOS_LOG_ERROR("UDP->CAN frame 0x%08lX couldn't be sent out due to %s", (unsigned long)message.Id, ErrorCodeStr[(int)err]);
							LOGGER::Journal(messagecodes::C::CAN_ERROR, message.Id);
						}
					}
					if (manual) continue;
					for (auto &rr : hosts)
					{
						this->currentHost = rr;
						rr->OfferMessage(*this, message);
					}
				}

				for (auto &rr : hosts)
				{
					if (manual) break;
					this->currentHost = rr;
					rr->Loop(*this);
				}
				RTOS_LOG_DEBUG("hal->AfterAppLoop(); 1");
				hal->AfterAppLoop();
				RTOS_LOG_DEBUG("hal->AfterAppLoop(); 2");
				//check problem and log them
				this->CheckAndLogHealth();
				RTOS_LOG_DEBUG("hal->CheckAndLogHealth();");
				xTaskDelayUntil(&xLastWakeTime, xFrequency);
			}
		}

		public:
		cNodemaster(sensact::hal::iHAL *hal, std::vector<AbstractBusmaster *> *busmasters, aCANMessageBuilderParser *canMBP) : hal(hal), busmasters(busmasters), canMBP(canMBP)
		{
			
		}

		

		void Setup(std::vector<sensact::iHost *> hosts)
		{
			this->hosts = hosts;
			this->currentNow = hal->GetMillisS64();
			hal->Setup();
			for (auto &bm : *this->busmasters)
			{
				if (bm->Setup(*hal) != ErrorCode::OK)
				{
					RTOS_LOG_ERROR("Busmaster reported error on Setup");
				}
			}
			PublishNodeEvent(currentNow, sensact::model::node::NodeID, eNodeEventType::NODE_STARTED, 0, 0);
			this->currentNow = hal->GetMillisS64();
			for (auto &rr : hosts)
			{
				this->currentHost = rr;
				rr->Setup(*this);
			}
			PublishNodeEvent(currentNow, sensact::model::node::NodeID, eNodeEventType::NODE_READY, 0, 0);

			RTOS_LOG_INFO("All Hosts have been configured. Now, %s is pleased to be at your service.\r\n", sensact::model::node::NodeDescription);
		}

		void RunEternalLoopInTask(void)
		{
			xTaskCreate([](void *p){((cNodemaster*)p)->task(); }, "NodemasterTask", 4096*4, this, 6, nullptr);
		}

		// Vor Setup() aufrufen, damit schon die Node-Events ueber die Bruecke gehen
		void SetUdpBridge(cUdpBridge *bridge)
		{
			udpBridge = bridge;
		}

		void PublishOnMessageBus(CANMessage &m, bool distributeLocally) override
		{
			ErrorCode err = SendOnMessageBus(m);
			if (err != ErrorCode::OK)
			{
				RTOS_LOG_ERROR("CAN Message couln't be sent out due to %s", ErrorCodeStr[(int)err]);
				LOGGER::Journal(messagecodes::C::CAN_ERROR, m.Id);
			}
			else
			{
				RTOS_LOG_DEBUG("Message successfully sent out %lu", m.Id);
			}
			if (!distributeLocally)
				return;
			for (auto &rr : hosts)
			{
				if (this->currentHost == rr)
					continue;
				rr->OfferMessage(*this, m);
			}
		}

		ErrorCode SetU16Output(u16 id, uint16_t value) override
		{
			appOutputShadow[id] = value;
			if (manualMode)
				return ErrorCode::OK;
			u16 busmasterIndex = id >> 14;
			if (this->busmasters->size() <= busmasterIndex)
				return ErrorCode::INDEX_OUT_OF_BOUNDS;
			u16 localIndex = id & 0x3FFF;
			return this->busmasters->at(busmasterIndex)->SetOutput(localIndex, value);
		}
		ErrorCode GetU16Input(u16 id, u16 &value) override
		{
			u16 busmasterIndex = id >> 14;
			if (this->busmasters->size() <= busmasterIndex)
				return ErrorCode::INDEX_OUT_OF_BOUNDS;
			u16 localIndex = id & 0x3FFF;
			return this->busmasters->at(busmasterIndex)->GetInput(localIndex, value);
		}

		tms_t Now() override
		{
			return currentNow;
		}

		char *GetStatusMessage()
		{
			char *pointer = statusMessageBuffer;
			size_t remainingLen = STATUS_MESSAGE_BUFLEN;
			for (auto &host : hosts)
			{
				int size = host->GetStatusMessage(*this, pointer, remainingLen);
				pointer += size;
				remainingLen -= size;
			}
			if (udpBridge && remainingLen > 1)
			{
				int size = udpBridge->StatusLine(pointer, remainingLen);
				pointer += size;
				remainingLen -= size;
			}
			*pointer = '\0';
			return statusMessageBuffer;
		}

		void OnBegin(webmanager::iWebmanagerCallback *callback) override
		{
			return;
		}
		
        void OnWifiConnect(webmanager::iWebmanagerCallback *callback) override{
			return;
		}
        void OnWifiDisconnect(webmanager::iWebmanagerCallback *callback) override{
			return;
		}
        void OnTimeUpdate(webmanager::iWebmanagerCallback *callback) override{
			return;
		}
        // Baut ranges (aus AppendValidInputRanges/AppendValidOutputRanges, s. busmaster.hh) in einen
        // vorserialisierten Scratch-Puffer -- gemeinsame Hilfsfunktion fuer RequestInputs/Outputs,
        // die sich nur im Encode-Helper (AppendResponseInputs.../AppendResponseOutputs...) unterscheiden.
        template <typename AppendFn>
        static size_t EncodeRanges(const std::vector<sensact::Range> &ranges, uint8_t *scratch, size_t scratchSize, AppendFn &&append, size_t &count)
        {
            size_t pos = 0;
            count = 0;
            for (auto &r : ranges)
            {
                WsProtocol::nodemaster::Range::Payload item{};
                item.start = r.start;
                item.end = r.end;
                item.name = r.name.c_str();
                size_t newPos = append(item, scratch, pos, scratchSize);
                if (newPos == 0) break;
                pos = newPos;
                count++;
            }
            return pos;
        }

        webmanager::eMessageReceiverResult ProvideWebsocketMessage(webmanager::iWebmanagerCallback *callback, WsProtocol::Responder &reply, const uint8_t *frame, size_t frameLen) override{
			const uint16_t namespaceId = reply.Request().namespaceId, messageTypeId = reply.Request().messageTypeId;
			if (namespaceId != WsProtocol::nodemaster::NAMESPACE_ID)
                return webmanager::eMessageReceiverResult::NOT_FOR_ME;
			switch (messageTypeId) {
			case WsProtocol::nodemaster::RequestInputs::TYPE_ID: {
				WsProtocol::nodemaster::RequestInputs::Payload req{};
				if (!WsProtocol::nodemaster::RequestInputs::Decode(frame, frameLen, req))
					return webmanager::eMessageReceiverResult::FOR_ME_BUT_FAILED;
				std::vector<sensact::Range> ranges;
				for (size_t busmaster_idx = 0; busmaster_idx < busmasters->size() && busmaster_idx < 4; busmaster_idx++) {
					auto busmaster = busmasters->at(busmaster_idx);
					if(busmaster==nullptr) continue;
					u16 msb_value = (u16)busmaster_idx << 14; // two MSBs select busmaster
					busmaster->AppendValidInputRanges(msb_value, ranges);
				}
				static uint8_t scratch[4096];
				size_t count = 0;
				size_t dataSize = EncodeRanges(ranges, scratch, sizeof(scratch), WsProtocol::nodemaster::AppendResponseInputsRangesRangeElement, count);
				WsProtocol::nodemaster::ResponseInputs::Payload resp{};
				resp.rangesData = scratch;
				resp.rangesCount = count;
				resp.rangesDataSize = dataSize;
				reply.Send(WsProtocol::nodemaster::ResponseInputs::Encode, resp);
				return webmanager::eMessageReceiverResult::OK;
			}
			case WsProtocol::nodemaster::RequestOutputs::TYPE_ID: {
				WsProtocol::nodemaster::RequestOutputs::Payload req{};
				if (!WsProtocol::nodemaster::RequestOutputs::Decode(frame, frameLen, req))
					return webmanager::eMessageReceiverResult::FOR_ME_BUT_FAILED;
				std::vector<sensact::Range> ranges;
				for (size_t busmaster_idx = 0; busmaster_idx < busmasters->size() && busmaster_idx < 4; busmaster_idx++) {
					auto busmaster = busmasters->at(busmaster_idx);
					if(busmaster==nullptr) continue;
					u16 msb_value = (u16)busmaster_idx << 14;
					busmaster->AppendValidOutputRanges(msb_value, ranges);
				}
				static uint8_t scratch[4096];
				size_t count = 0;
				size_t dataSize = EncodeRanges(ranges, scratch, sizeof(scratch), WsProtocol::nodemaster::AppendResponseOutputsRangesRangeElement, count);
				WsProtocol::nodemaster::ResponseOutputs::Payload resp{};
				resp.rangesData = scratch;
				resp.rangesCount = count;
				resp.rangesDataSize = dataSize;
				reply.Send(WsProtocol::nodemaster::ResponseOutputs::Encode, resp);
				return webmanager::eMessageReceiverResult::OK;
			}
			case WsProtocol::nodemaster::RequestSetOutput::TYPE_ID: {
				WsProtocol::nodemaster::RequestSetOutput::Payload req{};
				if (!WsProtocol::nodemaster::RequestSetOutput::Decode(frame, frameLen, req))
					return webmanager::eMessageReceiverResult::FOR_ME_BUT_FAILED;
				u16 index = req.index;
				u16 value = req.value;
				u16 busmasterIndex = index >> 14;
				bool success=false;
				if (busmasterIndex < busmasters->size() && busmasters->at(busmasterIndex)!=nullptr){
					u16 localIndex = index & 0x3FFF;
					success = (busmasters->at(busmasterIndex)->SetOutput(localIndex, value) == ErrorCode::OK);
				}
				WsProtocol::nodemaster::ResponseSetOutput::Payload resp{};
				resp.success = success;
				resp.index = index;
				resp.value = value;
				RTOS_LOG_INFO("SetOutput Request for index %u to value %u was %s", index, value, success?"successful":"unsuccessful");
				reply.Send(WsProtocol::nodemaster::ResponseSetOutput::Encode, resp);
				return webmanager::eMessageReceiverResult::OK;
			}
			case WsProtocol::nodemaster::RequestGetInput::TYPE_ID: {
				WsProtocol::nodemaster::RequestGetInput::Payload req{};
				if (!WsProtocol::nodemaster::RequestGetInput::Decode(frame, frameLen, req))
					return webmanager::eMessageReceiverResult::FOR_ME_BUT_FAILED;
				u16 index = req.index;
				u16 value = 0;
				bool success=false;
				u16 busmasterIndex = index >> 14;
				if (busmasterIndex < busmasters->size() && busmasters->at(busmasterIndex)!=nullptr){
					u16 localIndex = index & 0x3FFF;
					success = (busmasters->at(busmasterIndex)->GetInput(localIndex, value) == ErrorCode::OK);
				}
				WsProtocol::nodemaster::ResponseGetInput::Payload resp{};
				resp.index = index;
				resp.value = value;
				RTOS_LOG_DEBUG("GetInput Request for index %u was %s with value %u", index, success?"successful":"unsuccessful", value);
				reply.Send(WsProtocol::nodemaster::ResponseGetInput::Encode, resp);
				return webmanager::eMessageReceiverResult::OK;
			}
			case WsProtocol::nodemaster::RequestSetMode::TYPE_ID: {
				WsProtocol::nodemaster::RequestSetMode::Payload req{};
				if (!WsProtocol::nodemaster::RequestSetMode::Decode(frame, frameLen, req))
					return webmanager::eMessageReceiverResult::FOR_ME_BUT_FAILED;
				if (!req.queryOnly && manualMode.exchange(req.manual) != req.manual)
					RTOS_LOG_INFO("IO mode switched to %s", req.manual ? "MANUAL (apps stopped)" : "APPS");
				WsProtocol::nodemaster::ResponseMode::Payload resp{};
				resp.manual = manualMode.load();
				reply.Send(WsProtocol::nodemaster::ResponseMode::Encode, resp);
				return webmanager::eMessageReceiverResult::OK;
			}
			default:
                return webmanager::eMessageReceiverResult::NOT_FOR_ME;  // the requester gets UnknownMessage
			}
		}
	};
}

#undef TAG