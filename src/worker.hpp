#ifndef WORKER_HPP
#define WORKER_HPP

#include <string>
#include "parser.hpp"
#include "ipc.hpp"

struct ResultadoEjecucion {
    MetricasParciales metricas;
    double tiempo_segundos = 0.0;
    long fallos_menores = 0;
    long fallos_mayores = 0;
    long vmrss_kb = 0;
};

long obtener_vmrss_kb();

ResultadoEjecucion ejecutar_lote_mmap(const std::string& ruta, int num_hilos);
ResultadoEjecucion ejecutar_lote_read(const std::string& ruta, int num_hilos);

void ejecutar_trabajador_proceso(
    int indice,
    const std::string& ruta,
    const std::string& modo,
    int num_hilos,
    MemoriaCompartida* shm,
    int fd_pipe_escritura
);

#endif
