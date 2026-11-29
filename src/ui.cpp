#include "ui.hpp"
#include <ncurses.h>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <fstream>
#include <cstdio>
#include <ctime>

void iniciar_ncurses() {
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    nodelay(stdscr, TRUE);
    curs_set(0);
    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(1, COLOR_CYAN, -1);    // Títulos
        init_pair(2, COLOR_GREEN, -1);   // OK / 2xx
        init_pair(3, COLOR_YELLOW, -1);  // Advertencia / 3xx / Pausado
        init_pair(4, COLOR_RED, -1);     // Error / 4xx-5xx / Caído
    }
}

void cerrar_ncurses() {
    endwin();
}

static const char* nombre_estado(int st) {
    switch (st) {
        case ESTADO_INICIANDO:  return "INICIANDO";
        case ESTADO_EJECUTANDO: return "ACTIVO";
        case ESTADO_TERMINADO:  return "TERMINADO";
        case ESTADO_CAIDO:      return "CAIDO (KILL)";
        default:                return "ERROR";
    }
}

struct ResumenGlobal {
    uint64_t total_peticiones = 0;
    uint64_t malformadas = 0;
    uint64_t bytes = 0;
    uint64_t c2xx = 0, c3xx = 0, c4xx = 0, c5xx = 0;
    std::vector<std::pair<std::string, uint64_t>> top_ips;
    std::vector<std::pair<std::string, uint64_t>> top_urls;
    std::vector<std::pair<std::string, double>> top_lentas;
};

static ResumenGlobal consolidar_global(MemoriaCompartida* shm) {
    ResumenGlobal g;
    std::unordered_map<std::string, uint64_t> mapa_ips;
    std::unordered_map<std::string, uint64_t> mapa_urls;
    std::unordered_map<std::string, std::pair<double, uint64_t>> mapa_lentas;

    sem_wait(&shm->semaforo);
    for (int i = 0; i < shm->num_trabajadores; ++i) {
        const SlotTrabajador& s = shm->slots[i];
        g.total_peticiones += s.total_peticiones;
        g.malformadas += s.lineas_malformadas;
        g.bytes += s.bytes_totales;
        g.c2xx += s.codigos_2xx;
        g.c3xx += s.codigos_3xx;
        g.c4xx += s.codigos_4xx;
        g.c5xx += s.codigos_5xx;

        for (int k = 0; k < MAX_TOP; ++k) {
            if (s.top_ips[k].conteo > 0) {
                mapa_ips[s.top_ips[k].clave] += s.top_ips[k].conteo;
            }
            if (s.top_urls[k].conteo > 0) {
                mapa_urls[s.top_urls[k].clave] += s.top_urls[k].conteo;
            }
            if (s.top_lentas[k].conteo > 0) {
                auto& acc = mapa_lentas[s.top_lentas[k].url];
                acc.first += s.top_lentas[k].promedio_seg * s.top_lentas[k].conteo;
                acc.second += s.top_lentas[k].conteo;
            }
        }
    }
    sem_post(&shm->semaforo);

    g.top_ips.assign(mapa_ips.begin(), mapa_ips.end());
    std::sort(g.top_ips.begin(), g.top_ips.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

    g.top_urls.assign(mapa_urls.begin(), mapa_urls.end());
    std::sort(g.top_urls.begin(), g.top_urls.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

    for (const auto& p : mapa_lentas) {
        if (p.second.second > 0) {
            g.top_lentas.emplace_back(p.first, p.second.first / static_cast<double>(p.second.second));
        }
    }
    std::sort(g.top_lentas.begin(), g.top_lentas.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

    return g;
}

void dibujar_panel(MemoriaCompartida* shm, const std::string& modo, int num_hilos,
                   double segundos_transcurridos, const std::string& ultimo_evento_pipe,
                   const std::string& mensaje_usuario) {
    erase();
    int filas = 0, cols = 0;
    getmaxyx(stdscr, filas, cols);
    if (filas < 18 || cols < 70) {
        mvprintw(0, 0, "Terminal muy pequena (%dx%d). Amplia la ventana (min 70x18).", cols, filas);
        refresh();
        return;
    }

    ResumenGlobal g = consolidar_global(shm);
    double rps = (segundos_transcurridos > 0.05) ? (g.total_peticiones / segundos_transcurridos) : 0.0;
    double mb = static_cast<double>(g.bytes) / (1024.0 * 1024.0);

    // Encabezado
    attron(A_BOLD | COLOR_PAIR(1));
    mvprintw(0, 0, "LogPulse 2026-2 | Modo: %s | Hilos/trabajador: %d | Tiempo: %.1fs",
             modo.c_str(), num_hilos, segundos_transcurridos);
    attroff(A_BOLD | COLOR_PAIR(1));

    if (shm->pausado) {
        attron(A_BOLD | COLOR_PAIR(3));
        mvprintw(0, cols - 14, "[ PAUSADO ]");
        attroff(A_BOLD | COLOR_PAIR(3));
    }

    mvhline(1, 0, ACS_HLINE, cols);

    // Resumen numérico
    mvprintw(2, 0, "Peticiones: %lu (%.0f req/s) | Bytes: %.2f MB | Malformadas: %lu",
             g.total_peticiones, rps, mb, g.malformadas);

    attron(COLOR_PAIR(2));
    mvprintw(3, 0, "2xx: %lu", g.c2xx);
    attroff(COLOR_PAIR(2));
    attron(COLOR_PAIR(3));
    mvprintw(3, 18, "3xx: %lu", g.c3xx);
    attroff(COLOR_PAIR(3));
    attron(COLOR_PAIR(4));
    mvprintw(3, 36, "4xx: %lu   5xx: %lu", g.c4xx, g.c5xx);
    attroff(COLOR_PAIR(4));

    mvhline(4, 0, ACS_HLINE, cols);

    // Tabla de procesos trabajadores
    attron(A_BOLD);
    mvprintw(5, 0, "TRABAJADORES (Procesos hijo via fork + shm):");
    attroff(A_BOLD);
    int linea = 6;
    sem_wait(&shm->semaforo);
    for (int i = 0; i < shm->num_trabajadores && linea < 6 + MAX_TRABAJADORES; ++i) {
        const SlotTrabajador& s = shm->slots[i];
        int color = (s.estado == ESTADO_CAIDO || s.estado == ESTADO_ERROR) ? 4 :
                    (s.estado == ESTADO_TERMINADO ? 3 : 2);
        attron(COLOR_PAIR(color));
        mvprintw(linea, 2, "#%d PID:%-6d [%-12s]", i, s.pid, nombre_estado(s.estado));
        attroff(COLOR_PAIR(color));
        mvprintw(linea, 32, "Req:%-9lu Err:%-7lu Archivo: %s",
                 s.total_peticiones, s.codigos_4xx + s.codigos_5xx, s.archivo);
        linea++;
    }
    sem_post(&shm->semaforo);

    mvhline(linea, 0, ACS_HLINE, cols);
    linea++;

    // Tres columnas: Top 10 IPs | Top 10 URLs | Top 10 Lentas
    int col1 = 0;
    int col2 = cols / 3;
    int col3 = (2 * cols) / 3;

    attron(A_BOLD | COLOR_PAIR(1));
    mvprintw(linea, col1, "TOP 10 IPs");
    mvprintw(linea, col2, "TOP 10 URLs PEDIDAS");
    mvprintw(linea, col3, "TOP 10 URLs LENTAS (prom)");
    attroff(A_BOLD | COLOR_PAIR(1));
    linea++;

    for (int r = 0; r < MAX_TOP && (linea + r) < filas - 2; ++r) {
        if (r < static_cast<int>(g.top_ips.size())) {
            mvprintw(linea + r, col1, "%2d. %-15s (%lu)", r + 1,
                     g.top_ips[r].first.c_str(), g.top_ips[r].second);
        }
        if (r < static_cast<int>(g.top_urls.size())) {
            mvprintw(linea + r, col2, "%2d. %-20.20s (%lu)", r + 1,
                     g.top_urls[r].first.c_str(), g.top_urls[r].second);
        }
        if (r < static_cast<int>(g.top_lentas.size())) {
            mvprintw(linea + r, col3, "%2d. %-18.18s %.3fs", r + 1,
                     g.top_lentas[r].first.c_str(), g.top_lentas[r].second);
        }
    }

    // Barra inferior de estado y controles
    mvhline(filas - 2, 0, ACS_HLINE, cols);
    mvprintw(filas - 1, 0, "[q] Salir  [p] Pausar/Reanudar  [e] Exportar CSV | Pipe: %s | %s",
             ultimo_evento_pipe.c_str(), mensaje_usuario.c_str());

    refresh();
}

std::string exportar_metricas_csv(MemoriaCompartida* shm) {
    std::time_t ahora = std::time(nullptr);
    char nombre[64];
    std::snprintf(nombre, sizeof(nombre), "metricas_logpulse_%ld.csv", static_cast<long>(ahora));

    ResumenGlobal g = consolidar_global(shm);
    std::ofstream out(nombre);
    if (!out.is_open()) return "Error al crear CSV";

    out << "seccion,clave,valor,extra\n";
    out << "resumen,total_peticiones," << g.total_peticiones << ",\n";
    out << "resumen,lineas_malformadas," << g.malformadas << ",\n";
    out << "resumen,bytes_totales," << g.bytes << ",\n";
    out << "resumen,http_2xx," << g.c2xx << ",\n";
    out << "resumen,http_3xx," << g.c3xx << ",\n";
    out << "resumen,http_4xx," << g.c4xx << ",\n";
    out << "resumen,http_5xx," << g.c5xx << ",\n";

    for (size_t i = 0; i < std::min<size_t>(MAX_TOP, g.top_ips.size()); ++i) {
        out << "top_ip," << g.top_ips[i].first << "," << g.top_ips[i].second << ",\n";
    }
    for (size_t i = 0; i < std::min<size_t>(MAX_TOP, g.top_urls.size()); ++i) {
        out << "top_url," << g.top_urls[i].first << "," << g.top_urls[i].second << ",\n";
    }
    for (size_t i = 0; i < std::min<size_t>(MAX_TOP, g.top_lentas.size()); ++i) {
        out << "top_lenta," << g.top_lentas[i].first << "," << g.top_lentas[i].second << ",segundos\n";
    }

    out.close();
    return std::string("Exportado: ") + nombre;
}
