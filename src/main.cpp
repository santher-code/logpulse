#include <iostream>
#include <vector>
#include <string>
#include <algorithm>
#include <iomanip>
#include <cstring>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include "parser.hpp"
#include "worker.hpp"
#include "ipc.hpp"

volatile sig_atomic_t senal_salida = 0;
volatile sig_atomic_t senal_hijo = 0;

void manejar_salida(int) {
    senal_salida = 1;
}

void manejar_sigchld(int) {
    senal_hijo = 1;
}

void imprimir_comparativa(const ResultadoEjecucion& res, const std::string& metodo, int hilos) {
    const auto& m = res.metricas;
    double rps = (res.tiempo_segundos > 0) ? (m.total_peticiones / res.tiempo_segundos) : 0.0;
    std::cout << "\n=== LogPulse (" << metodo << " | " << hilos << " hilos) ===\n";
    std::cout << std::fixed << std::setprecision(4);
    std::cout << "Tiempo: " << res.tiempo_segundos << " s (" << static_cast<long>(rps) << " req/s)\n";
    std::cout << "Fallos pagina -> Menores: " << res.fallos_menores
              << " | Mayores: " << res.fallos_mayores
              << " | VmRSS: " << res.vmrss_kb << " KB\n";
    std::cout << "Peticiones: " << m.total_peticiones << " | Malformadas: " << m.lineas_malformadas << "\n";
}

int main(int argc, char* argv[]) {
    std::string modo = "lote";
    int num_hilos = 4;
    bool comparar = false;
    std::vector<std::string> archivos;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-m" && i + 1 < argc) {
            modo = argv[++i];
        } else if (arg == "-t" && i + 1 < argc) {
            num_hilos = std::clamp(std::stoi(argv[++i]), 1, 16);
        } else if (arg == "--comparar") {
            comparar = true;
        } else {
            archivos.push_back(arg);
        }
    }

    if (archivos.empty() || (modo != "lote" && modo != "vivo")) {
        std::cerr << "Uso: " << argv[0] << " [-m lote|vivo] [-t N] [--comparar] archivo1 [archivo2...]\n";
        return 1;
    }

    if (comparar) {
        auto r_mmap = ejecutar_lote_mmap(archivos[0], num_hilos);
        imprimir_comparativa(r_mmap, "mmap()", num_hilos);
        auto r_read = ejecutar_lote_read(archivos[0], num_hilos);
        imprimir_comparativa(r_read, "read()", num_hilos);
        return 0;
    }

    if (archivos.size() > MAX_TRABAJADORES) {
        archivos.resize(MAX_TRABAJADORES);
    }

    // 1. Configurar manejadores de señales con sigaction
    struct sigaction sa_exit{};
    sa_exit.sa_handler = manejar_salida;
    sigemptyset(&sa_exit.sa_mask);
    sigaction(SIGINT, &sa_exit, nullptr);
    sigaction(SIGTERM, &sa_exit, nullptr);

    struct sigaction sa_chld{};
    sa_chld.sa_handler = manejar_sigchld;
    sigemptyset(&sa_chld.sa_mask);
    sa_chld.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sa_chld, nullptr);

    // 2. Crear Memoria Compartida POSIX + Semáforo pshared=1
    shm_unlink(NOMBRE_SHM); // Limpiar residuo previo si existiera
    int fd_shm = shm_open(NOMBRE_SHM, O_CREAT | O_RDWR, 0666);
    if (fd_shm < 0) {
        perror("shm_open");
        return 1;
    }
    if (ftruncate(fd_shm, sizeof(MemoriaCompartida)) < 0) {
        perror("ftruncate");
        return 1;
    }
    auto* shm = static_cast<MemoriaCompartida*>(
        mmap(nullptr, sizeof(MemoriaCompartida), PROT_READ | PROT_WRITE, MAP_SHARED, fd_shm, 0)
    );
    close(fd_shm);
    if (shm == MAP_FAILED) {
        perror("mmap shm");
        return 1;
    }
    std::memset(shm, 0, sizeof(MemoriaCompartida));
    sem_init(&shm->semaforo, 1, 1);
    shm->num_trabajadores = static_cast<int>(archivos.size());

    // 3. Crear tubería de estado
    int tuberia[2];
    if (pipe(tuberia) < 0) {
        perror("pipe");
        return 1;
    }
    fcntl(tuberia[0], F_SETFL, O_NONBLOCK);

    // 4. Lanzar un proceso trabajador (fork) por cada archivo
    std::vector<pid_t> pids_hijos(archivos.size(), -1);
    for (size_t i = 0; i < archivos.size(); ++i) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid == 0) {
            // Proceso Hijo (Trabajador)
            close(tuberia[0]);
            // Restaurar señales por defecto en el hijo para que el coordinador controle
            std::signal(SIGINT, SIG_IGN);
            ejecutar_trabajador_proceso(static_cast<int>(i), archivos[i], modo, num_hilos, shm, tuberia[1]);
            munmap(shm, sizeof(MemoriaCompartida));
            _exit(0);
        }
        pids_hijos[i] = pid;
    }
    close(tuberia[1]);

    std::cout << "[Coordinador PID " << getpid() << "] Iniciado en modo '" << modo
              << "' con " << archivos.size() << " trabajador(es).\n";

    // 5. Bucle de supervisión del Coordinador
    while (!senal_salida) {
        // Leer mensajes de estado de la tubería
        MensajePipe msg{};
        while (read(tuberia[0], &msg, sizeof(msg)) == sizeof(msg)) {
            std::cout << "[Pipe] Trabajador #" << msg.indice_trabajador
                      << " (PID " << msg.pid << ") -> " << msg.evento << "\n";
        }

        // Revisar si algún hijo murió (SIGCHLD)
        if (senal_hijo) {
            senal_hijo = 0;
            int status = 0;
            pid_t muerto;
            while ((muerto = waitpid(-1, &status, WNOHANG)) > 0) {
                for (size_t i = 0; i < pids_hijos.size(); ++i) {
                    if (pids_hijos[i] == muerto) {
                        sem_wait(&shm->semaforo);
                        if (WIFSIGNALED(status) || shm->slots[i].estado != ESTADO_TERMINADO) {
                            shm->slots[i].estado = ESTADO_CAIDO;
                            std::cout << "[ALERTA] Trabajador #" << i << " (PID " << muerto
                                      << ") cayo inesperadamente!\n";
                        }
                        sem_post(&shm->semaforo);
                    }
                }
            }
        }

        // Mostrar resumen rápido en consola
        sem_wait(&shm->semaforo);
        uint64_t total_req = 0, total_err = 0, activos = 0;
        for (int i = 0; i < shm->num_trabajadores; ++i) {
            total_req += shm->slots[i].total_peticiones;
            total_err += shm->slots[i].codigos_4xx + shm->slots[i].codigos_5xx;
            if (shm->slots[i].estado == ESTADO_EJECUTANDO || shm->slots[i].estado == ESTADO_INICIANDO) {
                activos++;
            }
        }
        sem_post(&shm->semaforo);

        std::cout << "\r[Estado] Activos: " << activos << "/" << shm->num_trabajadores
                  << " | Peticiones: " << total_req
                  << " | Errores HTTP (4xx/5xx): " << total_err << "   " << std::flush;

        if (modo == "lote" && activos == 0) {
            break;
        }
        usleep(500000);
    }

    // 6. Cierre limpio
    std::cout << "\n[Coordinador] Cerrando procesos y liberando recursos...\n";
    shm->terminar = true;
    for (pid_t pid : pids_hijos) {
        if (pid > 0) {
            waitpid(pid, nullptr, 0);
        }
    }
    close(tuberia[0]);
    sem_destroy(&shm->semaforo);
    munmap(shm, sizeof(MemoriaCompartida));
    shm_unlink(NOMBRE_SHM);
    std::cout << "[Coordinador] Recursos liberados. /dev/shm limpio.\n";
    return 0;
}
