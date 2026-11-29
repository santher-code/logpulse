#include "worker.hpp"
#include "buffer.hpp"
#include <vector>
#include <fstream>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/resource.h>

constexpr size_t TAM_LOTE = 256;
constexpr size_t CAP_BUFER = 64;

struct ArgsParseador {
    BuferAcotado* bufer;
    MetricasParciales* resultado_local;
};

static void* rutina_parseador(void* arg) {
    auto* datos = static_cast<ArgsParseador*>(arg);
    RegistroLog reg;

    while (true) {
        LoteLineas lote = datos->bufer->extraer();
        if (lote.es_pildora) {
            break;
        }
        for (const auto& linea : lote.lineas) {
            if (linea.empty()) continue;
            if (parsear_linea(linea, reg)) {
                datos->resultado_local->agregar(reg);
            } else {
                datos->resultado_local->lineas_malformadas++;
            }
        }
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
    std::vector<MetricasParciales> parciales(num_hilos);
    std::vector<ArgsParseador> args(num_hilos);

    for (int i = 0; i < num_hilos; ++i) {
        args[i] = {&bufer, &parciales[i]};
        pthread_create(&hilos[i], nullptr, rutina_parseador, &args[i]);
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
        res.metricas.fusionar(parciales[i]);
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
    std::vector<MetricasParciales> parciales(num_hilos);
    std::vector<ArgsParseador> args(num_hilos);

    for (int i = 0; i < num_hilos; ++i) {
        args[i] = {&bufer, &parciales[i]};
        pthread_create(&hilos[i], nullptr, rutina_parseador, &args[i]);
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
        res.metricas.fusionar(parciales[i]);
    }

    res.vmrss_kb = obtener_vmrss_kb();
    auto t_fin = std::chrono::steady_clock::now();
    getrusage(RUSAGE_SELF, &uso_fin);

    res.tiempo_segundos = std::chrono::duration<double>(t_fin - t_ini).count();
    res.fallos_menores = uso_fin.ru_minflt - uso_ini.ru_minflt;
    res.fallos_mayores = uso_fin.ru_majflt - uso_ini.ru_majflt;
    return res;
}
