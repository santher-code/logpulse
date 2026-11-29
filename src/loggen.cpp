#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <random>
#include <chrono>
#include <thread>
#include <cstdio>
#include <ctime>
#include <csignal>

volatile sig_atomic_t ejecutando = 1;

void manejar_senal(int) {
    ejecutando = 0;
}

std::string obtener_fecha_actual() {
    std::time_t ahora = std::time(nullptr);
    std::tm tm_local{};
    localtime_r(&ahora, &tm_local);
    char buffer[64];
    std::strftime(buffer, sizeof(buffer), "%d/%b/%Y:%H:%M:%S %z", &tm_local);
    return std::string(buffer);
}

int main(int argc, char* argv[]) {
    std::signal(SIGINT, manejar_senal);
    std::signal(SIGTERM, manejar_senal);

    std::string ruta_salida = "data/access.log";
    long total_lineas = 0;
    int tasa_por_seg = 10;
    bool rotar = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-o" && i + 1 < argc) {
            ruta_salida = argv[++i];
        } else if (arg == "-n" && i + 1 < argc) {
            total_lineas = std::stol(argv[++i]);
        } else if (arg == "-r" && i + 1 < argc) {
            tasa_por_seg = std::stoi(argv[++i]);
        } else if (arg == "--rotar") {
            rotar = true;
        }
    }

    const std::vector<std::string> ips = {
        "192.168.10.24", "10.0.0.15", "172.16.5.8", "192.168.1.101",
        "200.118.45.12", "181.54.22.90", "190.24.11.3", "192.168.10.50",
        "10.0.0.99", "172.16.8.14", "45.76.12.88", "8.8.8.8"
    };
    const std::vector<std::string> metodos = {"GET", "GET", "GET", "POST", "PUT", "DELETE"};
    const std::vector<std::string> urls = {
        "/index.html", "/api/notas?id=42", "/login", "/api/usuarios",
        "/productos/detalle?cat=3", "/static/app.js", "/api/reportes",
        "/contacto", "/api/pagos", "/perfil", "/buscar?q=linux"
    };
    const std::vector<int> codigos = {200, 200, 200, 200, 201, 301, 302, 400, 403, 404, 500, 503};
    const std::vector<std::string> agentes = {
        "Mozilla/5.0", "curl/7.81.0", "PostmanRuntime/7.32", "Chrome/120.0"
    };

    std::mt19937 gen(42);
    std::uniform_int_distribution<size_t> dist_ip(0, ips.size() - 1);
    std::uniform_int_distribution<size_t> dist_met(0, metodos.size() - 1);
    std::uniform_int_distribution<size_t> dist_url(0, urls.size() - 1);
    std::uniform_int_distribution<size_t> dist_cod(0, codigos.size() - 1);
    std::uniform_int_distribution<size_t> dist_ag(0, agentes.size() - 1);
    std::uniform_int_distribution<int> dist_bytes(200, 15000);
    std::uniform_real_distribution<double> dist_tiempo(0.005, 1.850);
    std::uniform_int_distribution<int> dist_corrupta(1, 200);

    std::ofstream archivo(ruta_salida, std::ios::app);
    if (!archivo.is_open()) {
        std::cerr << "Error al abrir " << ruta_salida << "\n";
        return 1;
    }

    long escritas = 0;
    int num_rotacion = 1;
    std::string fecha_fija = "09/Nov/2026:14:03:51 -0500";

    while (ejecutando) {
        if (total_lineas > 0 && escritas >= total_lineas) break;

        if (dist_corrupta(gen) == 1) {
            archivo << "LINEA_CORRUPTA_SIN_FORMATO_VALIDO " << escritas << "\n";
        } else {
            char linea[512];
            const std::string& fecha = (total_lineas > 0) ? fecha_fija : obtener_fecha_actual();
            std::snprintf(linea, sizeof(linea),
                "%s [%s] \"%s %s HTTP/1.1\" %d %d \"%s\" %.3f\n",
                ips[dist_ip(gen)].c_str(),
                fecha.c_str(),
                metodos[dist_met(gen)].c_str(),
                urls[dist_url(gen)].c_str(),
                codigos[dist_cod(gen)],
                dist_bytes(gen),
                agentes[dist_ag(gen)].c_str(),
                dist_tiempo(gen)
            );
            archivo << linea;
        }

        escritas++;

        if (total_lineas == 0) {
            archivo.flush();
            if (tasa_por_seg > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1000 / tasa_por_seg));
            }
            if (rotar && (escritas % 50 == 0)) {
                archivo.close();
                std::string respaldo = ruta_salida + "." + std::to_string(num_rotacion++);
                std::rename(ruta_salida.c_str(), respaldo.c_str());
                archivo.open(ruta_salida, std::ios::app);
                std::cout << "[loggen] Archivo rotado a " << respaldo << "\n";
            }
        }
    }

    archivo.close();
    std::cout << "[loggen] Listo. Lineas generadas: " << escritas << " en " << ruta_salida << "\n";
    return 0;
}
