#include <iostream>
#include <vector>
#include <algorithm>
#include <iomanip>
#include "parser.hpp"
#include "worker.hpp"

void imprimir_resumen(const ResultadoEjecucion& res, const std::string& metodo, int hilos) {
    const auto& m = res.metricas;
    double rps = (res.tiempo_segundos > 0) ? (m.total_peticiones / res.tiempo_segundos) : 0.0;

    std::cout << "\n=== LogPulse (" << metodo << " | " << hilos << " hilos) ===\n";
    std::cout << std::fixed << std::setprecision(4);
    std::cout << "Tiempo: " << res.tiempo_segundos << " s (" << static_cast<long>(rps) << " req/s)\n";
    std::cout << "Fallos pagina -> Menores: " << res.fallos_menores
              << " | Mayores: " << res.fallos_mayores
              << " | VmRSS: " << res.vmrss_kb << " KB\n";
    std::cout << "Peticiones validas: " << m.total_peticiones
              << " | Malformadas: " << m.lineas_malformadas << "\n";
    std::cout << "HTTP 2xx: " << m.codigos_2xx
              << " | 3xx: " << m.codigos_3xx
              << " | 4xx: " << m.codigos_4xx
              << " | 5xx: " << m.codigos_5xx << "\n";
    std::cout << "Bytes totales: " << m.bytes_totales << "\n";

    // Top 5 de muestra en consola
    std::vector<std::pair<std::string, uint64_t>> top_ips(m.conteo_ips.begin(), m.conteo_ips.end());
    std::sort(top_ips.begin(), top_ips.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });
    std::cout << "Top 3 IPs: ";
    for (size_t i = 0; i < std::min<size_t>(3, top_ips.size()); ++i) {
        std::cout << top_ips[i].first << " (" << top_ips[i].second << ")  ";
    }
    std::cout << "\n";
}

int main(int argc, char* argv[]) {
    int num_hilos = 4;
    bool comparar = false;
    std::string ruta_archivo;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-t" && i + 1 < argc) {
            num_hilos = std::stoi(argv[++i]);
            if (num_hilos < 1) num_hilos = 1;
            if (num_hilos > 16) num_hilos = 16;
        } else if (arg == "--comparar") {
            comparar = true;
        } else if (arg == "-m" && i + 1 < argc) {
            ++i; // Reservado para modo lote/vivo
        } else {
            ruta_archivo = arg;
        }
    }

    if (ruta_archivo.empty()) {
        std::cerr << "Uso: " << argv[0] << " [-m lote|vivo] [-t N] [--comparar] <archivo.log>\n";
        return 1;
    }

    auto res_mmap = ejecutar_lote_mmap(ruta_archivo, num_hilos);
    imprimir_resumen(res_mmap, "mmap()", num_hilos);

    if (comparar) {
        auto res_read = ejecutar_lote_read(ruta_archivo, num_hilos);
        imprimir_resumen(res_read, "read()", num_hilos);
    }

    return 0;
}
