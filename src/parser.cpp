#include "parser.hpp"
#include <cstdlib>

bool parsear_linea(const std::string& linea, RegistroLog& out) {
    // 1. Extraer IP (hasta el primer espacio)
    size_t pos_espacio1 = linea.find(' ');
    if (pos_espacio1 == std::string::npos || pos_espacio1 == 0) return false;
    out.ip = linea.substr(0, pos_espacio1);

    // 2. Extraer fecha entre [ y ]
    size_t pos_corchete_ini = linea.find('[', pos_espacio1);
    size_t pos_corchete_fin = linea.find(']', pos_corchete_ini);
    if (pos_corchete_ini == std::string::npos || pos_corchete_fin == std::string::npos) return false;
    out.fecha = linea.substr(pos_corchete_ini + 1, pos_corchete_fin - pos_corchete_ini - 1);

    // 3. Extraer petición entre comillas: "METODO /ruta?query HTTP/1.1"
    size_t pos_comilla1 = linea.find('"', pos_corchete_fin);
    size_t pos_comilla2 = linea.find('"', pos_comilla1 + 1);
    if (pos_comilla1 == std::string::npos || pos_comilla2 == std::string::npos) return false;

    std::string peticion = linea.substr(pos_comilla1 + 1, pos_comilla2 - pos_comilla1 - 1);
    size_t sep_met = peticion.find(' ');
    if (sep_met == std::string::npos) return false;
    out.metodo = peticion.substr(0, sep_met);

    size_t sep_url = peticion.find(' ', sep_met + 1);
    std::string url_completa = (sep_url == std::string::npos)
        ? peticion.substr(sep_met + 1)
        : peticion.substr(sep_met + 1, sep_url - sep_met - 1);
    if (url_completa.empty()) return false;

    // Quitar cadena de consulta (?...) según la sección 10 del enunciado
    size_t pos_query = url_completa.find('?');
    out.url = (pos_query != std::string::npos) ? url_completa.substr(0, pos_query) : url_completa;

    // 4. Extraer código HTTP y bytes después de la segunda comilla
    const char* ptr = linea.c_str() + pos_comilla2 + 1;
    char* fin_num = nullptr;

    long codigo = std::strtol(ptr, &fin_num, 10);
    if (fin_num == ptr || codigo < 100 || codigo > 599) return false;
    out.codigo_http = static_cast<int>(codigo);

    ptr = fin_num;
    long long bytes = std::strtoll(ptr, &fin_num, 10);
    if (fin_num == ptr || bytes < 0) {
        // En Apache/Nginx a veces los bytes vienen como '-' cuando son 0
        while (*ptr == ' ') ptr++;
        if (*ptr == '-') {
            out.bytes = 0;
            fin_num = const_cast<char*>(ptr + 1);
        } else {
            return false;
        }
    } else {
        out.bytes = static_cast<uint64_t>(bytes);
    }

    // 5. Saltar Referer/User-Agent entre comillas y buscar tiempo de respuesta opcional al final
    size_t pos_resto = static_cast<size_t>(fin_num - linea.c_str());
    size_t ultima_comilla = linea.rfind('"');
    out.tiene_tiempo = false;
    out.tiempo_respuesta = 0.0;

    if (ultima_comilla != std::string::npos && ultima_comilla >= pos_resto) {
        const char* ptr_tiempo = linea.c_str() + ultima_comilla + 1;
        char* fin_tiempo = nullptr;
        double tiempo = std::strtod(ptr_tiempo, &fin_tiempo);
        if (fin_tiempo != ptr_tiempo && tiempo >= 0.0) {
            out.tiempo_respuesta = tiempo;
            out.tiene_tiempo = true;
        }
    }

    return true;
}

void MetricasParciales::agregar(const RegistroLog& reg) {
    total_peticiones++;
    bytes_totales += reg.bytes;

    if (reg.codigo_http >= 200 && reg.codigo_http < 300) codigos_2xx++;
    else if (reg.codigo_http >= 300 && reg.codigo_http < 400) codigos_3xx++;
    else if (reg.codigo_http >= 400 && reg.codigo_http < 500) codigos_4xx++;
    else if (reg.codigo_http >= 500 && reg.codigo_http < 600) codigos_5xx++;

    conteo_ips[reg.ip]++;
    auto& stat = stats_urls[reg.url];
    stat.conteo++;
    if (reg.tiene_tiempo) {
        stat.conteo_con_tiempo++;
        stat.suma_tiempos += reg.tiempo_respuesta;
    }
}

void MetricasParciales::fusionar(const MetricasParciales& otra) {
    total_peticiones += otra.total_peticiones;
    lineas_malformadas += otra.lineas_malformadas;
    bytes_totales += otra.bytes_totales;
    codigos_2xx += otra.codigos_2xx;
    codigos_3xx += otra.codigos_3xx;
    codigos_4xx += otra.codigos_4xx;
    codigos_5xx += otra.codigos_5xx;

    for (const auto& par : otra.conteo_ips) {
        conteo_ips[par.first] += par.second;
    }
    for (const auto& par : otra.stats_urls) {
        auto& dst = stats_urls[par.first];
        dst.conteo += par.second.conteo;
        dst.conteo_con_tiempo += par.second.conteo_con_tiempo;
        dst.suma_tiempos += par.second.suma_tiempos;
    }
}
