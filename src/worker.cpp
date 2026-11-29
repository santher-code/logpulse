#include "worker.hpp"
#include "buffer.hpp"
#include <vector>
#include <fstream>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/inotify.h>

constexpr size_t TAM_LOTE = 256;
constexpr size_t CAP_BUFER = 64;

struct ContextoParseador {
    BuferAcotado* bufer;
    MetricasParciales parcial;
    pthread_mutex_t mtx;

    ContextoParseador() { pthread_mutex_init(&mtx, nullptr); }
    ~ContextoParseador() { pthread_mutex_destroy(&mtx); }
};

static void* rutina_parseador(void* arg) {
    auto* ctx = static_cast<ContextoParseador*>(arg);
    RegistroLog reg;

    while (true) {
        LoteLineas lote = ctx->bufer->extraer();
        if (lote.es_pildora) {
            break;
        }
        pthread_mutex_lock(&ctx->mtx);
        for (const auto& linea : lote.lineas) {
            if (linea.empty()) continue;
            if (parsear_linea(linea, reg)) {
                ctx->parcial.agregar(reg);
            } else {
                ctx->parcial.lineas_malformadas++;
            }
        }
        pthread_mutex_unlock(&ctx->mtx);
    }
    return nullptr;
}

long obtener_vmrss_kb() {
    std::ifstream status("/proc/self/status");
    std::string clave;
    while (status >> clave) {
        if (clave == "VmRSS:") {
            long kb = 0;
            status >> kb;
            return kb;
        }
    }
    return 0;
}

ResultadoEjecucion ejecutar_lote_mmap(const std::string& ruta, int num_hilos) {
    ResultadoEjecucion res;
    struct rusage uso_ini{}, uso_fin{};
    getrusage(RUSAGE_SELF, &uso_ini);
    auto t_ini = std::chrono::steady_clock::now();

    int fd = open(ruta.c_str(), O_RDONLY);
    if (fd < 0) return res;

    struct stat st{};
    if (fstat(fd, &st) < 0 || st.st_size == 0) {
        close(fd);
        return res;
    }
    size_t tam_archivo = static_cast<size_t>(st.st_size);

    void* mapa = mmap(nullptr, tam_archivo, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapa == MAP_FAILED) return res;

    madvise(mapa, tam_archivo, MADV_SEQUENTIAL);

    BuferAcotado bufer(CAP_BUFER);
    std::vector<pthread_t> hilos(num_hilos);
    std::vector<ContextoParseador> contextos(num_hilos);

    for (int i = 0; i < num_hilos; ++i) {
        contextos[i].bufer = &bufer;
        pthread_create(&hilos[i], nullptr, rutina_parseador, &contextos[i]);
    }

    const char* inicio = static_cast<const char*>(mapa);
    const char* fin = inicio + tam_archivo;
    const char* cursor = inicio;

    LoteLineas lote_actual;
    lote_actual.lineas.reserve(TAM_LOTE);

    while (cursor < fin) {
        const char* salto = static_cast<const char*>(std::memchr(cursor, '\n', fin - cursor));
        size_t len = salto ? static_cast<size_t>(salto - cursor) : static_cast<size_t>(fin - cursor);
        if (len > 0 && cursor[len - 1] == '\r') len--;

        lote_actual.lineas.emplace_back(cursor, len);
        if (lote_actual.lineas.size() == TAM_LOTE) {
            bufer.empujar(std::move(lote_actual));
            lote_actual = LoteLineas{};
            lote_actual.lineas.reserve(TAM_LOTE);
        }
        cursor = salto ? (salto + 1) : fin;
    }

    if (!lote_actual.lineas.empty()) {
        bufer.empujar(std::move(lote_actual));
    }

    for (int i = 0; i < num_hilos; ++i) {
        LoteLineas pildora;
        pildora.es_pildora = true;
        bufer.empujar(std::move(pildora));
    }

    for (int i = 0; i < num_hilos; ++i) {
        pthread_join(hilos[i], nullptr);
        res.metricas.fusionar(contextos[i].parcial);
    }

    res.vmrss_kb = obtener_vmrss_kb();
    munmap(mapa, tam_archivo);

    auto t_fin = std::chrono::steady_clock::now();
    getrusage(RUSAGE_SELF, &uso_fin);

    res.tiempo_segundos = std::chrono::duration<double>(t_fin - t_ini).count();
    res.fallos_menores = uso_fin.ru_minflt - uso_ini.ru_minflt;
    res.fallos_mayores = uso_fin.ru_majflt - uso_ini.ru_majflt;
    return res;
}

ResultadoEjecucion ejecutar_lote_read(const std::string& ruta, int num_hilos) {
    ResultadoEjecucion res;
    struct rusage uso_ini{}, uso_fin{};
    getrusage(RUSAGE_SELF, &uso_ini);
    auto t_ini = std::chrono::steady_clock::now();

    int fd = open(ruta.c_str(), O_RDONLY);
    if (fd < 0) return res;

    BuferAcotado bufer(CAP_BUFER);
    std::vector<pthread_t> hilos(num_hilos);
    std::vector<ContextoParseador> contextos(num_hilos);

    for (int i = 0; i < num_hilos; ++i) {
        contextos[i].bufer = &bufer;
        pthread_create(&hilos[i], nullptr, rutina_parseador, &contextos[i]);
    }

    constexpr size_t TAM_CHUNK = 65536;
    std::vector<char> bloque(TAM_CHUNK);
    std::string sobrante;
    LoteLineas lote_actual;
    lote_actual.lineas.reserve(TAM_LOTE);

    ssize_t leidos = 0;
    while ((leidos = read(fd, bloque.data(), TAM_CHUNK)) > 0) {
        size_t pos = 0;
        for (ssize_t i = 0; i < leidos; ++i) {
            if (bloque[i] == '\n') {
                sobrante.append(bloque.data() + pos, i - pos);
                if (!sobrante.empty() && sobrante.back() == '\r') sobrante.pop_back();
                lote_actual.lineas.push_back(std::move(sobrante));
                sobrante.clear();
                pos = i + 1;

                if (lote_actual.lineas.size() == TAM_LOTE) {
                    bufer.empujar(std::move(lote_actual));
                    lote_actual = LoteLineas{};
                    lote_actual.lineas.reserve(TAM_LOTE);
                }
            }
        }
        if (pos < static_cast<size_t>(leidos)) {
            sobrante.append(bloque.data() + pos, leidos - pos);
        }
    }
    close(fd);

    if (!sobrante.empty()) {
        lote_actual.lineas.push_back(std::move(sobrante));
    }
    if (!lote_actual.lineas.empty()) {
        bufer.empujar(std::move(lote_actual));
    }

    for (int i = 0; i < num_hilos; ++i) {
        LoteLineas pildora;
        pildora.es_pildora = true;
        bufer.empujar(std::move(pildora));
    }

    for (int i = 0; i < num_hilos; ++i) {
        pthread_join(hilos[i], nullptr);
        res.metricas.fusionar(contextos[i].parcial);
    }

    res.vmrss_kb = obtener_vmrss_kb();
    auto t_fin = std::chrono::steady_clock::now();
    getrusage(RUSAGE_SELF, &uso_fin);

    res.tiempo_segundos = std::chrono::duration<double>(t_fin - t_ini).count();
    res.fallos_menores = uso_fin.ru_minflt - uso_ini.ru_minflt;
    res.fallos_mayores = uso_fin.ru_majflt - uso_ini.ru_majflt;
    return res;
}

// --- Lógica de publicación a Memoria Compartida ---

struct ArgsPublicador {
    int indice;
    MemoriaCompartida* shm;
    std::vector<ContextoParseador>* contextos;
    bool* detener;
    uint64_t* offset_compartido;
};

static void volcar_metricas_a_shm(int indice, MemoriaCompartida* shm,
                                  std::vector<ContextoParseador>& contextos,
                                  uint64_t offset) {
    MetricasParciales total;
    for (auto& ctx : contextos) {
        pthread_mutex_lock(&ctx.mtx);
        total.fusionar(ctx.parcial);
        pthread_mutex_unlock(&ctx.mtx);
    }

    // Calcular Top 10 IPs
    std::vector<std::pair<std::string, uint64_t>> v_ips(total.conteo_ips.begin(), total.conteo_ips.end());
    std::sort(v_ips.begin(), v_ips.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

    // Calcular Top 10 URLs más pedidas y Top 10 URLs más lentas
    std::vector<std::pair<std::string, uint64_t>> v_urls;
    std::vector<std::pair<std::string, std::pair<double, uint64_t>>> v_lentas;
    v_urls.reserve(total.stats_urls.size());
    v_lentas.reserve(total.stats_urls.size());

    for (const auto& par : total.stats_urls) {
        v_urls.emplace_back(par.first, par.second.conteo);
        if (par.second.conteo_con_tiempo > 0) {
            double prom = par.second.suma_tiempos / static_cast<double>(par.second.conteo_con_tiempo);
            v_lentas.emplace_back(par.first, std::make_pair(prom, par.second.conteo_con_tiempo));
        }
    }
    std::sort(v_urls.begin(), v_urls.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::sort(v_lentas.begin(), v_lentas.end(), [](const auto& a, const auto& b) {
        return a.second.first > b.second.first;
    });

    sem_wait(&shm->semaforo);
    SlotTrabajador& slot = shm->slots[indice];
    slot.offset_actual = offset;
    slot.total_peticiones = total.total_peticiones;
    slot.lineas_malformadas = total.lineas_malformadas;
    slot.bytes_totales = total.bytes_totales;
    slot.codigos_2xx = total.codigos_2xx;
    slot.codigos_3xx = total.codigos_3xx;
    slot.codigos_4xx = total.codigos_4xx;
    slot.codigos_5xx = total.codigos_5xx;

    std::memset(slot.top_ips, 0, sizeof(slot.top_ips));
    for (size_t i = 0; i < std::min<size_t>(MAX_TOP, v_ips.size()); ++i) {
        std::snprintf(slot.top_ips[i].clave, MAX_STR_LEN, "%s", v_ips[i].first.c_str());
        slot.top_ips[i].conteo = v_ips[i].second;
    }

    std::memset(slot.top_urls, 0, sizeof(slot.top_urls));
    for (size_t i = 0; i < std::min<size_t>(MAX_TOP, v_urls.size()); ++i) {
        std::snprintf(slot.top_urls[i].clave, MAX_STR_LEN, "%s", v_urls[i].first.c_str());
        slot.top_urls[i].conteo = v_urls[i].second;
    }

    std::memset(slot.top_lentas, 0, sizeof(slot.top_lentas));
    for (size_t i = 0; i < std::min<size_t>(MAX_TOP, v_lentas.size()); ++i) {
        std::snprintf(slot.top_lentas[i].url, MAX_STR_LEN, "%s", v_lentas[i].first.c_str());
        slot.top_lentas[i].promedio_seg = v_lentas[i].second.first;
        slot.top_lentas[i].conteo = v_lentas[i].second.second;
    }
    sem_post(&shm->semaforo);
}

static void* rutina_publicador(void* arg) {
    auto* args = static_cast<ArgsPublicador*>(arg);
    while (!(*args->detener)) {
        usleep(250000); // Publicar cada 250 ms
        volcar_metricas_a_shm(args->indice, args->shm, *args->contextos, *args->offset_compartido);
    }
    return nullptr;
}

static void enviar_estado_pipe(int fd_pipe, int indice, int pid, const char* evento) {
    MensajePipe msg{};
    msg.indice_trabajador = indice;
    msg.pid = pid;
    std::snprintf(msg.evento, sizeof(msg.evento), "%s", evento);
    ssize_t ignorado = write(fd_pipe, &msg, sizeof(msg));
    (void)ignorado;
}

static void leer_disponible_fd(int fd, std::string& sobrante, BuferAcotado& bufer,
                               LoteLineas& lote_actual, uint64_t& offset) {
    char bloque[32768];
    ssize_t leidos = 0;
    while ((leidos = read(fd, bloque, sizeof(bloque))) > 0) {
        offset += static_cast<uint64_t>(leidos);
        size_t pos = 0;
        for (ssize_t i = 0; i < leidos; ++i) {
            if (bloque[i] == '\n') {
                sobrante.append(bloque + pos, i - pos);
                if (!sobrante.empty() && sobrante.back() == '\r') sobrante.pop_back();
                lote_actual.lineas.push_back(std::move(sobrante));
                sobrante.clear();
                pos = i + 1;

                if (lote_actual.lineas.size() == TAM_LOTE) {
                    bufer.empujar(std::move(lote_actual));
                    lote_actual = LoteLineas{};
                    lote_actual.lineas.reserve(TAM_LOTE);
                }
            }
        }
        if (pos < static_cast<size_t>(leidos)) {
            sobrante.append(bloque + pos, leidos - pos);
        }
    }
    if (!lote_actual.lineas.empty()) {
        bufer.empujar(std::move(lote_actual));
        lote_actual = LoteLineas{};
        lote_actual.lineas.reserve(TAM_LOTE);
    }
}

void ejecutar_trabajador_proceso(
    int indice,
    const std::string& ruta,
    const std::string& modo,
    int num_hilos,
    MemoriaCompartida* shm,
    int fd_pipe_escritura
) {
    int mi_pid = getpid();
    sem_wait(&shm->semaforo);
    shm->slots[indice].pid = mi_pid;
    shm->slots[indice].estado = ESTADO_EJECUTANDO;
    std::snprintf(shm->slots[indice].archivo, MAX_RUTA_LEN, "%s", ruta.c_str());
    sem_post(&shm->semaforo);

    enviar_estado_pipe(fd_pipe_escritura, indice, mi_pid, "INICIO");

    BuferAcotado bufer(CAP_BUFER);
    std::vector<pthread_t> hilos(num_hilos);
    std::vector<ContextoParseador> contextos(num_hilos);

    for (int i = 0; i < num_hilos; ++i) {
        contextos[i].bufer = &bufer;
        pthread_create(&hilos[i], nullptr, rutina_parseador, &contextos[i]);
    }

    bool detener_publicador = false;
    uint64_t offset_actual = 0;
    ArgsPublicador args_pub{indice, shm, &contextos, &detener_publicador, &offset_actual};
    pthread_t hilo_pub;
    pthread_create(&hilo_pub, nullptr, rutina_publicador, &args_pub);

    if (modo == "lote") {
        int fd = open(ruta.c_str(), O_RDONLY);
        struct stat st{};
        if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0) {
            size_t tam = static_cast<size_t>(st.st_size);
            void* mapa = mmap(nullptr, tam, PROT_READ, MAP_PRIVATE, fd, 0);
            close(fd);
            if (mapa != MAP_FAILED) {
                madvise(mapa, tam, MADV_SEQUENTIAL);
                const char* inicio = static_cast<const char*>(mapa);
                const char* fin = inicio + tam;
                const char* cursor = inicio;
                LoteLineas lote_actual;
                lote_actual.lineas.reserve(TAM_LOTE);

                while (cursor < fin && !shm->terminar) {
                    while (shm->pausado && !shm->terminar) {
                        usleep(100000);
                    }
                    const char* salto = static_cast<const char*>(std::memchr(cursor, '\n', fin - cursor));
                    size_t len = salto ? static_cast<size_t>(salto - cursor) : static_cast<size_t>(fin - cursor);
                    if (len > 0 && cursor[len - 1] == '\r') len--;

                    lote_actual.lineas.emplace_back(cursor, len);
                    if (lote_actual.lineas.size() == TAM_LOTE) {
                        bufer.empujar(std::move(lote_actual));
                        lote_actual = LoteLineas{};
                        lote_actual.lineas.reserve(TAM_LOTE);
                    }
                    cursor = salto ? (salto + 1) : fin;
                    offset_actual = static_cast<uint64_t>(cursor - inicio);
                }
                if (!lote_actual.lineas.empty()) {
                    bufer.empujar(std::move(lote_actual));
                }
                munmap(mapa, tam);
            }
        } else {
            if (fd >= 0) close(fd);
            enviar_estado_pipe(fd_pipe_escritura, indice, mi_pid, "ERROR");
        }
    } else {
        // Modo en vivo con inotify + detección de rotación por cambio de inodo
        int fd_log = open(ruta.c_str(), O_RDONLY);
        if (fd_log < 0) {
            enviar_estado_pipe(fd_pipe_escritura, indice, mi_pid, "ERROR");
        } else {
            struct stat st_actual{};
            fstat(fd_log, &st_actual);
            ino_t inodo_actual = st_actual.st_ino;
            // Nos ubicamos al final actual para procesar solo lo nuevo
            off_t pos_ini = lseek(fd_log, 0, SEEK_END);
            offset_actual = (pos_ini > 0) ? static_cast<uint64_t>(pos_ini) : 0;

            // Obtener directorio padre para vigilar creación/renombrado en rotación
            std::string dir_padre = ".";
            size_t ultima_barra = ruta.find_last_of('/');
            if (ultima_barra != std::string::npos) {
                dir_padre = ruta.substr(0, ultima_barra);
            }

            int fd_inotify = inotify_init1(IN_NONBLOCK);
            int wd_dir = inotify_add_watch(fd_inotify, dir_padre.c_str(), IN_MODIFY | IN_MOVED_TO | IN_CREATE);
            int wd_file = inotify_add_watch(fd_inotify, ruta.c_str(), IN_MODIFY | IN_MOVE_SELF | IN_ATTRIB);

            std::string sobrante;
            LoteLineas lote_actual;
            lote_actual.lineas.reserve(TAM_LOTE);
            char buf_eventos[4096];

            struct pollfd pfd{};
            pfd.fd = fd_inotify;
            pfd.events = POLLIN;

            while (!shm->terminar) {
                if (shm->pausado) {
                    usleep(100000);
                    continue;
                }

                int ret = poll(&pfd, 1, 250);
                if (ret > 0 && (pfd.revents & POLLIN)) {
                    ssize_t len_ev = read(fd_inotify, buf_eventos, sizeof(buf_eventos));
                    (void)len_ev;
                }

                // 1. Leer cualquier dato pendiente en el descriptor abierto
                leer_disponible_fd(fd_log, sobrante, bufer, lote_actual, offset_actual);

                // 2. Comprobar si la ruta apunta ahora a un inodo distinto (rotación)
                struct stat st_ruta{};
                if (stat(ruta.c_str(), &st_ruta) == 0 && st_ruta.st_ino != inodo_actual) {
                    // Drenar últimos bytes del archivo rotado antes de cerrarlo
                    leer_disponible_fd(fd_log, sobrante, bufer, lote_actual, offset_actual);
                    close(fd_log);

                    fd_log = open(ruta.c_str(), O_RDONLY);
                    if (fd_log >= 0) {
                        inodo_actual = st_ruta.st_ino;
                        offset_actual = 0;
                        if (wd_file >= 0) inotify_rm_watch(fd_inotify, wd_file);
                        wd_file = inotify_add_watch(fd_inotify, ruta.c_str(), IN_MODIFY | IN_MOVE_SELF | IN_ATTRIB);
                        leer_disponible_fd(fd_log, sobrante, bufer, lote_actual, offset_actual);
                    }
                }
            }

            if (wd_file >= 0) inotify_rm_watch(fd_inotify, wd_file);
            if (wd_dir >= 0) inotify_rm_watch(fd_inotify, wd_dir);
            close(fd_inotify);
            if (fd_log >= 0) close(fd_log);
        }
    }

    // Cierre ordenado: enviar píldoras venenosas y esperar hilos
    for (int i = 0; i < num_hilos; ++i) {
        LoteLineas pildora;
        pildora.es_pildora = true;
        bufer.empujar(std::move(pildora));
    }
    for (int i = 0; i < num_hilos; ++i) {
        pthread_join(hilos[i], nullptr);
    }

    detener_publicador = true;
    pthread_join(hilo_pub, nullptr);
    volcar_metricas_a_shm(indice, shm, contextos, offset_actual);

    sem_wait(&shm->semaforo);
    shm->slots[indice].estado = ESTADO_TERMINADO;
    sem_post(&shm->semaforo);

    enviar_estado_pipe(fd_pipe_escritura, indice, mi_pid, "FIN");
    close(fd_pipe_escritura);
}
