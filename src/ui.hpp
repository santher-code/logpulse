#ifndef UI_HPP
#define UI_HPP

#include <string>
#include "ipc.hpp"

void iniciar_ncurses();
void cerrar_ncurses();
void dibujar_panel(MemoriaCompartida* shm, const std::string& modo, int num_hilos,
                   double segundos_transcurridos, const std::string& ultimo_evento_pipe,
                   const std::string& mensaje_usuario);
std::string exportar_metricas_csv(MemoriaCompartida* shm);

#endif
