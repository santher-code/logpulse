#include <iostream>
#include <fstream>
#include <vector>
#include <algorithm>
#include <chrono>
#include "parser.hpp"

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Uso: " << argv[0] << " <archivo.log>\n";
        return 1;
    }

    std::string ruta = argv[argc - 1];
    std::ifstream archivo(ruta);
    if (!archivo.is_open()) {
        std::cerr << "No se pudo abrir: " << ruta << "\n";
        return 1;
    }

    auto inicio = std::chrono::steady_clock::now();
    MetricasParciales metricas;
    std::string linea;
    RegistroLog reg;

    while (std::getline(archivo, linea)) {
        if (linea.empty()) continue;
        if (parsear_linea(linea, reg)) {
            metricas.agregar(reg);
        } else {
            metricas.lineas_malformadas++;
        }
    }

    auto fin = std::chrono::steady_clock::now();
    double segundos = std::chrono::duration<double>(fin - inicio).count();

    std::cout << "=== Prueba de Parseador ===\n";
    std::cout << "Tiempo: " << segundos << " s\n";
    std::cout << "Peticiones validas: " << metricas.total_peticiones << "\n";
    std::cout << "Lineas malformadas: " << metricas.lineas_malformadas << "\n";
    std::cout << "HTTP 2xx: " << metricas.codigos_2xx
              << " | 3xx: " << metricas.codigos_3xx
              << " | 4xx: " << metricas.codigos_4xx
              << " | 5xx: " << metricas.codigos_5xx << "\n";
    std::cout << "Bytes totales: " << metricas.bytes_totales << "\n";
    return 0;
}
