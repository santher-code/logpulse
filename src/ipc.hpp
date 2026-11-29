#ifndef IPC_HPP
#define IPC_HPP

#include <cstdint>
#include <semaphore.h>

constexpr int MAX_TRABAJADORES = 16;
constexpr int MAX_TOP = 10;
constexpr int MAX_STR_LEN = 128;
constexpr int MAX_RUTA_LEN = 256;
constexpr const char* NOMBRE_SHM = "/logpulse_shm_2026";

enum EstadoTrabajador {
    ESTADO_INICIANDO = 0,
    ESTADO_EJECUTANDO = 1,
    ESTADO_TERMINADO = 2,
    ESTADO_CAIDO = 3,
    ESTADO_ERROR = 4
};

struct EntradaTopConteo {
    char clave[MAX_STR_LEN];
    uint64_t conteo;
};

struct EntradaTopTiempo {
    char url[MAX_STR_LEN];
    double promedio_seg;
    uint64_t conteo;
};

struct SlotTrabajador {
    int pid;
    char archivo[MAX_RUTA_LEN];
    int estado; // EstadoTrabajador
    uint64_t offset_actual;

    uint64_t total_peticiones;
    uint64_t lineas_malformadas;
    uint64_t bytes_totales;
    uint64_t codigos_2xx;
    uint64_t codigos_3xx;
    uint64_t codigos_4xx;
    uint64_t codigos_5xx;

    EntradaTopConteo top_ips[MAX_TOP];
    EntradaTopConteo top_urls[MAX_TOP];
    EntradaTopTiempo top_lentas[MAX_TOP];
};

struct MemoriaCompartida {
    sem_t semaforo;
    int num_trabajadores;
    bool pausado;
    bool terminar;
    SlotTrabajador slots[MAX_TRABAJADORES];
};

struct MensajePipe {
    int indice_trabajador;
    int pid;
    char evento[32]; // "INICIO", "FIN", "ERROR"
};

#endif
