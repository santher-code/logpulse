Sistema concurrente y multiproceso desarrollado en **C++17** bajo Linux para el procesamiento y monitoreo en tiempo real de registros de acceso HTTP (formato Apache/Nginx).

## Integrantes del Equipo

* **Integrante 1:** santiago herrera tovar 
* **Integrante 2:** andrey zorrilla 
* **Integrante 3:** miguel delgado 
* **Integrante 4:** sebastian lara 
---

## Arquitectura del Sistema

LogPulse divide el procesamiento en dos niveles de concurrencia:

1. **Proceso Coordinador (`src/main.cpp`):**
   * Crea un **Proceso Trabajador** independiente mediante `fork()` por cada archivo `.log` recibido como argumento (hasta 16 trabajadores simultáneos).
   * Gestiona la comunicación entre procesos mediante **Memoria Compartida POSIX** (`/logpulse_shm_2026` con `shm_open` y `mmap`), protegida por un **semáforo POSIX** (`pshared = 1`), y una **tubería anónima (`pipe`)** para eventos de estado (`INICIO`, `FIN`, `ERROR`).
   * Captura señales del sistema (`SIGINT`, `SIGTERM`, `SIGCHLD`) con `sigaction` y detecta caídas inesperadas de trabajadores mediante `waitpid()`.
   * Renderiza el panel interactivo en consola con **`ncurses`** (`src/ui.cpp`).

2. **Procesos Trabajadores (`src/worker.cpp`):**
   * **Hilo Lector:** En modo `lote` mapea el archivo completo en memoria virtual con `mmap()` y `madvise(MADV_SEQUENTIAL)`. En modo `vivo` utiliza `inotify` y `poll()` junto con verificación de cambio de inodo (`fstat`) para soportar rotación de logs sin pérdida ni duplicación de líneas.
   * **Búfer Circular Acotado (`src/buffer.hpp`):** Cola de capacidad fija sincronizada con `pthread_mutex_t` y variables de condición (`pthread_cond_t`), evitando espera activa.
   * **Pool de $N$ Hilos Parseadores (`src/parser.cpp`):** Extraen lotes de líneas en paralelo, validan la estructura del registro, clasifican códigos HTTP (`2xx`, `3xx`, `4xx`, `5xx`), contabilizan líneas malformadas y calculan métricas de tráfico y latencia hasta recibir la señal de parada (*píldora venenosa*).
   * **Hilo Publicador:** Consolida periódicamente las métricas parciales y actualiza los rankings **Top 10** en la memoria compartida.

---

## Requisitos y Dependencias

* Sistema operativo **Linux** (probado en Ubuntu).
* Compilador `g++` con soporte para **C++17** y `pthread`.
* Librería de desarrollo `ncurses` (`libncurses-dev`).
* Utilidad `make`.

Instalación de dependencias en Ubuntu/Debian:
```bash
sudo apt update
