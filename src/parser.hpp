#ifndef PARSER_HPP
#define PARSER_HPP

#include <string>
#include <unordered_map>
#include <cstdint>

struct RegistroLog {
    std::string ip;
    std::string fecha;
    std::string metodo;
    std::string url;
    int codigo_http = 0;
    uint64_t bytes = 0;
    double tiempo_respuesta = 0.0;
    bool tiene_tiempo = false;
};

struct EstadisticaUrl {
    uint64_t conteo = 0;
    uint64_t conteo_con_tiempo = 0;
    double suma_tiempos = 0.0;
};

struct MetricasParciales {
    uint64_t total_peticiones = 0;
    uint64_t lineas_malformadas = 0;
    uint64_t bytes_totales = 0;
    uint64_t codigos_2xx = 0;
    uint64_t codigos_3xx = 0;
    uint64_t codigos_4xx = 0;
    uint64_t codigos_5xx = 0;

    std::unordered_map<std::string, uint64_t> conteo_ips;
    std::unordered_map<std::string, EstadisticaUrl> stats_urls;

    void agregar(const RegistroLog& reg);
    void fusionar(const MetricasParciales& otra);
};

bool parsear_linea(const std::string& linea, RegistroLog& out);

#endif
