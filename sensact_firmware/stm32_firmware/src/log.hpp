#pragma once
// Leitet das Log von rto5s (RTOS_LOG_*) auf die Konsole USART1 (log.cpp).

// Vor dem ersten Log-Aufruf in main(), gleich nach board::init(): vorher gehen Meldungen verloren.
void log_init() noexcept;

// true: ein loggender Thread wartet auf Platz im Sendepuffer, statt die Zeile zu verwerfen
// (begrenzt, s. log.cpp). Nur aus einem Thread des laufenden Kernels und nur im Anlauf, wenn viele
// Zeilen auf einmal kommen; im Betrieb wartet das Log nie.
void log_wait_for_console(bool wait) noexcept;
