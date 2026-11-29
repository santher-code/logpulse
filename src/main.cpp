#include <iostream>
#include <vector>
#include <string>
#include <algorithm>
#include <iomanip>
#include <chrono>
#include <cstring>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ncurses.h>
#include "parser.hpp"
#include "worker.hpp"
#include "ipc.hpp"
#include "ui.hpp"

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

    shm_unlink(NOMBRE_SHM);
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

    int tuberia[2];
    if (pipe(tuberia) < 0) {
        perror("pipe");
        return 1;
    }
    fcntl(tuberia[0], F_SETFL, O_NONBLOCK);

    std::vector<pid_t> pids_hijos(archivos.size(), -1);
    for (size_t i = 0; i < archivos.size(); ++i) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid == 0) {
            close(tuberia[0]);
            std::signal(SIGINT, SIG_IGN);
            ejecutar_trabajador_proceso(static_cast<int>(i), archivos[i], modo, num_hilos, shm, tuberia[1]);
            munmap(shm, sizeof(MemoriaCompartida));
            _exit(0);
        }
        pids_hijos[i] = pid;
    }
    close(tuberia[1]);

    iniciar_ncurses();
    auto t_inicio = std::chrono::steady_clock::now();
    std::string ultimo_evento = "Esperando...";
    std::string mensaje_usuario = "Listo";
    bool tiempo_congelado = false;
    double tiempo_final = 0.0;

    while (!senal_salida) {
        // 1. Leer eventos de estado de la tubería
        MensajePipe msg{};
        while (read(tuberia[0], &msg, sizeof(msg)) == sizeof(msg)) {
            ultimo_evento = "#" + std::to_string(msg.indice_trabajador) +
                            " (PID " + std::to_string(msg.pid) + ") " + msg.evento;
        }

        // 2. Detectar si algún trabajador murió (SIGCHLD)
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
                            mensaje_usuario = "ALERTA: Trabajador #" + std::to_string(i) +
                                              " (PID " + std::to_string(muerto) + ") cayo!";
                        }
                        sem_post(&shm->semaforo);
                    }
                }
            }
        }

        // 3. Leer teclado no bloqueante
        int tecla = getch();
        if (tecla == 'q' || tecla == 'Q') {
            break;
        } else if (tecla == 'p' || tecla == 'P') {
            shm->pausado = !shm->pausado;
            mensaje_usuario = shm->pausado ? "Ejecucion pausada" : "Ejecucion reanudada";
        } else if (tecla == 'e' || tecla == 'E') {
            mensaje_usuario = exportar_metricas_csv(shm);
        }

        // 4. Calcular tiempo transcurrido (se congela si todos terminaron en modo lote)
        int activos = 0;
        sem_wait(&shm->semaforo);
        for (int i = 0; i < shm->num_trabajadores; ++i) {
            if (shm->slots[i].estado == ESTADO_EJECUTANDO || shm->slots[i].estado == ESTADO_INICIANDO) {
                activos++;
            }
        }
        sem_post(&shm->semaforo);

        double transcurrido = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_inicio).count();
        if (modo == "lote" && activos == 0) {
            if (!tiempo_congelado) {
                tiempo_final = transcurrido;
                tiempo_congelado = true;
                mensaje_usuario = "Lote finalizado. Presiona [e] CSV o [q] salir";
            }
            transcurrido = tiempo_final;
        }

        dibujar_panel(shm, modo, num_hilos, transcurrido, ultimo_evento, mensaje_usuario);
        usleep(100000); // Refresco 10 veces por segundo
    }

    cerrar_ncurses();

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
    std::cout << "[LogPulse] Cierre limpio completado.\n";
    return 0;
}
