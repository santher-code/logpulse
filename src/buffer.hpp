#ifndef BUFFER_HPP
#define BUFFER_HPP

#include <vector>
#include <string>
#include <pthread.h>

struct LoteLineas {
    std::vector<std::string> lineas;
    bool es_pildora = false;
};

class BuferAcotado {
private:
    std::vector<LoteLineas> cola;
    size_t capacidad;
    size_t cabeza = 0;
    size_t final = 0;
    size_t conteo = 0;

    pthread_mutex_t mtx;
    pthread_cond_t no_lleno;
    pthread_cond_t no_vacio;

public:
    explicit BuferAcotado(size_t cap) : cola(cap), capacidad(cap) {
        pthread_mutex_init(&mtx, nullptr);
        pthread_cond_init(&no_lleno, nullptr);
        pthread_cond_init(&no_vacio, nullptr);
    }

    ~BuferAcotado() {
        pthread_mutex_destroy(&mtx);
        pthread_cond_destroy(&no_lleno);
        pthread_cond_destroy(&no_vacio);
    }

    void empujar(LoteLineas&& lote) {
        pthread_mutex_lock(&mtx);
        while (conteo == capacidad) {
            pthread_cond_wait(&no_lleno, &mtx);
        }
        cola[final] = std::move(lote);
        final = (final + 1) % capacidad;
        conteo++;
        pthread_cond_signal(&no_vacio);
        pthread_mutex_unlock(&mtx);
    }

    LoteLineas extraer() {
        pthread_mutex_lock(&mtx);
        while (conteo == 0) {
            pthread_cond_wait(&no_vacio, &mtx);
        }
        LoteLineas lote = std::move(cola[cabeza]);
        cabeza = (cabeza + 1) % capacidad;
        conteo--;
        pthread_cond_signal(&no_lleno);
        pthread_mutex_unlock(&mtx);
        return lote;
    }
};

#endif
