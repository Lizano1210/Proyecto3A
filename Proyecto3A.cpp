// ============================================================
//  Proyecto 3A  –  Compresor/Descompresor de archivos Huffman
//  Uso:
//    Comprimir:    huffman c <entrada> <salida.huf>
//    Descomprimir: huffman d <entrada.huf> <salida>
// ============================================================

#include <allegro5/allegro5.h>
#include <allegro5/allegro_font.h>
#include <allegro5/allegro_ttf.h>
#include <allegro5/allegro_primitives.h>
#include <allegro5/allegro_native_dialog.h>

#include <iostream>
#include <fstream>
#include <string>
#include <queue>
#include <unordered_map>
#include <vector>
#include <cstdint>
#include <sstream>
#include <filesystem>

namespace fs = std::filesystem;

//  NODO DEL ÁRBOL DE HUFFMAN
struct Nodo {
    uint8_t simbolo; // valor del byte que representa este nodo, solo tiene sentido en nodos hoja
    uint64_t frecuencia; // cantidad de veces que aparece el simbolo en el archivo original, determina la prioridad en el arbol
    Nodo* izq; // hijo izquierdo, representa el bit 0 al recorrer el arbol hacia abajo
    Nodo* der; // hijo derecho, representa el bit 1 al recorrer el arbol hacia abajo

    Nodo(uint8_t s, uint64_t f)
        : simbolo(s), frecuencia(f), izq(nullptr), der(nullptr) { // constructor para nodos hoja, sin hijos
    }

    Nodo(uint64_t f, Nodo* i, Nodo* d)
        : simbolo(0), frecuencia(f), izq(i), der(d) { // constructor para nodos internos, el simbolo no se usa
    }

    bool esHoja() const { return izq == nullptr && der == nullptr; } // un nodo es hoja si no tiene hijos
};

// Comparador para la cola de prioridad (min-heap)
struct Comparar {
    bool operator()(const Nodo* a, const Nodo* b) {
        return a->frecuencia > b->frecuencia; // invertido para que la cola entregue primero el nodo de menor frecuencia (min-heap)
    }
};


//  ESCRITOR DE BITS
//  Acumula bits en un buffer de 1 byte y los
//  escribe cuando se llena.
//  Operaciones clave:
//  buffer |= (1 << pos) entonces pone un 1 en la posición 'pos'
//  buffer &= ~(1 << pos) entonces pone un 0 (ya se hace implícito)
//  flush: escribe los bits restantes con 0s de relleno
class EscritorBits {
    std::ofstream& archivo;
    uint8_t buffer; // acumula bits hasta formar un byte completo antes de escribirlo al archivo
    int bitsUsados; // contador de cuantos bits del buffer ya fueron ocupados, al llegar a 8 se vacia
public:
    EscritorBits(std::ofstream& f) : archivo(f), buffer(0), bitsUsados(0) {}

    void escribirBit(int bit) {
        buffer = (buffer << 1) | (bit & 1); // << 1 desplaza los bits existentes a la izquierda, | coloca el nuevo bit en la posicion menos significativa
        bitsUsados++;
        if (bitsUsados == 8) { // buffer lleno, se escribe el byte completo al archivo
            archivo.put(static_cast<char>(buffer));
            buffer = 0;
            bitsUsados = 0;
        }
    }

    void escribirCodigo(const std::string& codigo) {
        for (char c : codigo)
            escribirBit(c == '1' ? 1 : 0); // convierte cada caracter del string en un bit real y lo escribe
    }

    int flush() {
        int padding = 0;
        while (bitsUsados != 0) {
            escribirBit(0); // rellena con ceros hasta completar el ultimo byte incompleto
            padding++;
        }
        return padding; // retorna cuantos bits de relleno se agregaron, necesario para descomprimir correctamente
    }
};


//  LECTOR DE BITS
//  Lee byte a byte y entrega bit a bit.
//  Operación clave:
//  (byte >> pos) & 1  → extrae el bit en posición 'pos'
class LectorBits {
    std::ifstream& archivo;
    uint8_t buffer; // byte leido del archivo del que se extraen los bits de uno en uno
    int bitsRestantes; // cuantos bits del buffer actual todavia no han sido entregados
public:
    LectorBits(std::ifstream& f) : archivo(f), buffer(0), bitsRestantes(0) {}

    int leerBit() {
        if (bitsRestantes == 0) {
            int c = archivo.get(); // lee el siguiente byte del archivo
            if (c == EOF) return -1;
            buffer = static_cast<uint8_t>(c);
            bitsRestantes = 8;
        }
        bitsRestantes--;
        return (buffer >> 7) & 1; // >> 7 mueve el bit mas significativo a la posicion 0, & 1 descarta el resto
    }

    int leer() {
        if (bitsRestantes == 0) {
            int c = archivo.get(); // carga un nuevo byte cuando se agotaron los bits del anterior
            if (c == EOF) return -1;
            buffer = static_cast<uint8_t>(c);
            bitsRestantes = 8;
        }
        int bit = (buffer >> 7) & 1; // extrae el bit mas significativo del buffer actual
        buffer <<= 1; // desplaza el buffer a la izquierda para que el siguiente bit quede en la posicion mas significativa
        bitsRestantes--;
        return bit;
    }
};

// RECURSOS DE COMPRESIÓN

//  PASO 1: Contar frecuencias de cada byte
std::unordered_map<uint8_t, uint64_t> contarFrecuencias(const std::string& ruta) {
    std::ifstream f(ruta, std::ios::binary); // abre en modo binario para leer cualquier tipo de archivo sin conversion
    if (!f) throw std::runtime_error("No se puede abrir: " + ruta);

    std::unordered_map<uint8_t, uint64_t> freq; // mapa donde la clave es el byte y el valor es cuantas veces aparece
    uint8_t byte;
    while (f.read(reinterpret_cast<char*>(&byte), 1)) // reinterpret_cast trata la direccion del uint8_t como char* para que read pueda escribir ahi
        freq[byte]++;
    return freq;
}


//  PASO 2: Construir el árbol de Huffman
Nodo* construirArbol(const std::unordered_map<uint8_t, uint64_t>& freq) {
    std::priority_queue<Nodo*, std::vector<Nodo*>, Comparar> pq; // cola de prioridad que entrega siempre el nodo de menor frecuencia primero

    for (auto& par : freq)
        pq.push(new Nodo(par.first, par.second)); // crea un nodo hoja por cada byte distinto encontrado

    if (pq.size() == 1) { // caso especial: si solo hay un simbolo distinto se crea un nodo interno ficticio para que el arbol tenga estructura valida
        Nodo* unico = pq.top(); pq.pop();
        pq.push(new Nodo(unico->frecuencia, unico, new Nodo(0, 0)));
    }

    while (pq.size() > 1) { // fusiona los dos nodos de menor frecuencia en un nodo interno hasta que queda uno solo que es la raiz
        Nodo* izq = pq.top(); pq.pop();
        Nodo* der = pq.top(); pq.pop();
        pq.push(new Nodo(izq->frecuencia + der->frecuencia, izq, der)); // el nuevo nodo interno hereda la suma de frecuencias de sus hijos
    }
    return pq.top(); // el ultimo nodo que queda es la raiz del arbol
}


//  PASO 3: Generar tabla de códigos (recorrido del árbol)
//  Izquierda = '0', Derecha = '1'
void generarCodigos(Nodo* nodo, const std::string& prefijo,
    std::unordered_map<uint8_t, std::string>& tabla)
{
    if (!nodo) return;
    if (nodo->esHoja()) {
        tabla[nodo->simbolo] = prefijo.empty() ? "0" : prefijo; // asigna el codigo acumulado al simbolo, si el arbol tiene un solo nodo se asigna "0" por defecto
        return;
    }
    generarCodigos(nodo->izq, prefijo + "0", tabla); // ir a la izquierda agrega un 0 al codigo
    generarCodigos(nodo->der, prefijo + "1", tabla); // ir a la derecha agrega un 1 al codigo
}


//  Serializar el árbol en el archivo comprimido
//  Formato: recorrido pre-orden
//  Hoja bit 1, luego 8 bits del símbolo
//  Interno bit 0, luego subárbol izq y der
void serializarArbol(Nodo* nodo, EscritorBits& wr) {
    if (nodo->esHoja()) {
        wr.escribirBit(1); // un 1 indica que el siguiente bloque es una hoja
        for (int i = 7; i >= 0; i--)
            wr.escribirBit((nodo->simbolo >> i) & 1); // escribe los 8 bits del simbolo de mayor a menor, >> i lleva cada bit a la posicion 0 y & 1 lo extrae
        return;
    }
    wr.escribirBit(0); // un 0 indica que es un nodo interno, no hay datos extra, solo se sigue recorriendo
    serializarArbol(nodo->izq, wr);
    serializarArbol(nodo->der, wr);
}


//  Deserializar el árbol desde el archivo
Nodo* deserializarArbol(LectorBits& lr) {
    int bit = lr.leer();
    if (bit == 1) { // si el bit es 1 entonces es una hoja, se leen los siguientes 8 bits para reconstruir el simbolo
        uint8_t simbolo = 0;
        for (int i = 0; i < 8; i++) {
            simbolo = (simbolo << 1) | lr.leer(); // << 1 hace espacio para el nuevo bit, | lo inserta en la posicion menos significativa
        }
        return new Nodo(simbolo, 0);
    }
    Nodo* izq = deserializarArbol(lr); // si el bit es 0 es nodo interno, se reconstruyen recursivamente sus dos subarboles
    Nodo* der = deserializarArbol(lr);
    return new Nodo(0, izq, der);
}

//  Liberar memoria del árbol
void liberarArbol(Nodo* nodo) {
    if (!nodo) return;
    liberarArbol(nodo->izq);
    liberarArbol(nodo->der);
    delete nodo;
}


//  COMPRESIÓN
//  Formato del archivo:
//  8 bytes cantidad de símbolos originales (uint64_t)
//  1 byte bits de padding al final
//    árbol serializado en bits
//    datos comprimidos en bits
void comprimir(const std::string& entrada, const std::string& salida) {
    // 1. Frecuencias
    auto freq = contarFrecuencias(entrada);
    if (freq.empty()) {
        std::cerr << "Archivo vacío.\n";
        return;
    }

    // 2. Árbol y tabla de códigos
    Nodo* raiz = construirArbol(freq);
    std::unordered_map<uint8_t, std::string> tabla;
    generarCodigos(raiz, "", tabla);

    // 3. Contar total de símbolos originales
    uint64_t totalSimbolos = 0;
    for (auto& par : freq) totalSimbolos += par.second;

    // 4. Abrir archivos
    std::ifstream fin(entrada, std::ios::binary); // modo binario para no alterar los bytes al leerlos
    std::ofstream fout(salida, std::ios::binary);
    if (!fin || !fout) throw std::runtime_error("Error abriendo archivos.");

    /* 5. Reservar espacio para el encabezado(se escribe después)
      8 bytes: total de símbolos
      1 byte:  padding */
    fout.write(reinterpret_cast<const char*>(&totalSimbolos), sizeof(totalSimbolos)); // escribe los 8 bytes del contador directamente en binario
    char paddingPlaceholder = 0;
    fout.put(paddingPlaceholder); // reserva 1 byte para el padding, se sobreescribe al final cuando ya se conoce el valor real

    // 6. Escribir árbol y datos
    EscritorBits wr(fout); // Lo llama pues serializar lo ocupara - |
    serializarArbol(raiz, wr); //  < -------------------------------|

    uint8_t byte;
    while (fin.read(reinterpret_cast<char*>(&byte), 1))
        wr.escribirCodigo(tabla[byte]); // busca el codigo Huffman del byte en la tabla y lo escribe bit a bit

    int padding = wr.flush(); // completa el ultimo byte con ceros y guarda cuantos bits de relleno se agregaron

    fout.seekp(sizeof(totalSimbolos)); // regresa al byte 8 del archivo donde esta reservado el espacio del padding
    fout.put(static_cast<char>(padding)); // sobreescribe el placeholder con el valor real de padding

    // 8. Estadísticas
    std::ifstream tmp(salida, std::ios::binary | std::ios::ate);
    uint64_t tamComprimido = tmp.tellg();
    std::cout << "Compresión completada.\n"
        << "  Símbolos:   " << totalSimbolos << " bytes\n"
        << "  Comprimido: " << tamComprimido << " bytes\n"
        << "  Ratio:      "
        << (100.0 * tamComprimido / totalSimbolos) << "%\n";

    liberarArbol(raiz);
}


//  DESCOMPRESIÓN
void descomprimir(const std::string& entrada, const std::string& salida) {
    std::ifstream fin(entrada, std::ios::binary);
    std::ofstream fout(salida, std::ios::binary);
    if (!fin || !fout) throw std::runtime_error("Error abriendo archivos.");

    // Leer encabezado
    uint64_t totalSimbolos = 0;
    fin.read(reinterpret_cast<char*>(&totalSimbolos), sizeof(totalSimbolos)); // lee los 8 bytes del encabezado para saber cuantos simbolos debe restaurar
    int padding = static_cast<uint8_t>(fin.get()); // lee el byte de padding, indica cuantos bits del ultimo byte son relleno y deben ignorarse

    LectorBits lr(fin);
    Nodo* raiz = deserializarArbol(lr); // reconstruye el arbol de Huffman original leyendo los bits del encabezado

    uint64_t escritos = 0;
    Nodo* actual = raiz;
    while (escritos < totalSimbolos) {
        int bit = lr.leer();
        if (bit == -1) break;

        actual = (bit == 0) ? actual->izq : actual->der; // cada bit leido baja un nivel en el arbol, 0 va a la izquierda y 1 a la derecha

        if (actual->esHoja()) {
            fout.put(static_cast<char>(actual->simbolo)); // al llegar a una hoja se encontro un simbolo completo, se escribe al archivo de salida
            escritos++;
            actual = raiz; // vuelve a la raiz para decodificar el siguiente simbolo
        }
    }

    std::cout << "Descompresión completada. "
        << escritos << " bytes restaurados.\n";

    liberarArbol(raiz);
}

// Recursos ALLEGRO

// Colores de la paleta
const ALLEGRO_COLOR COLOR_FONDO = al_map_rgb(18, 18, 28);
const ALLEGRO_COLOR COLOR_PANEL = al_map_rgb(28, 28, 45);
const ALLEGRO_COLOR COLOR_BORDE = al_map_rgb(80, 80, 120);
const ALLEGRO_COLOR COLOR_BTN_COMP = al_map_rgb(50, 120, 220);
const ALLEGRO_COLOR COLOR_BTN_DECOMP = al_map_rgb(50, 180, 120);
const ALLEGRO_COLOR COLOR_BTN_HOV = al_map_rgb(255, 255, 255);
const ALLEGRO_COLOR COLOR_TEXTO = al_map_rgb(220, 220, 240);
const ALLEGRO_COLOR COLOR_SUBTEXTO = al_map_rgb(140, 140, 180);
const ALLEGRO_COLOR COLOR_INPUT_BG = al_map_rgb(12, 12, 22);
const ALLEGRO_COLOR COLOR_INPUT_ACT = al_map_rgb(60, 60, 100);
const ALLEGRO_COLOR COLOR_OK = al_map_rgb(80, 220, 120);
const ALLEGRO_COLOR COLOR_ERR = al_map_rgb(220, 80, 80);

struct Boton {
    float x, y; // posicion de la esquina superior izquierda del boton en pixeles
    float w, h; // ancho y alto del boton en pixeles
    std::string etiqueta; // texto que se muestra dentro del boton
    ALLEGRO_COLOR color; // color de fondo del boton en estado normal
    bool hover = false; // true cuando el cursor esta encima del boton, se usa para el efecto de resaltado

    bool contiene(float mx, float my) const {
        return mx >= x && mx <= x + w && my >= y && my <= y + h; // comprueba si las coordenadas del mouse estan dentro del area rectangular del boton
    }

    void dibujar(ALLEGRO_FONT* fuente) const {
        al_draw_filled_rounded_rectangle(x, y, x + w, y + h, 8, 8, hover ? al_map_rgb( // si hover es true se aclara el color multiplicando sus componentes por 1.15
            std::min(255, (int)(((color.r) * 255) * 1.15f)),
            std::min(255, (int)(((color.g) * 255) * 1.15f)),
            std::min(255, (int)(((color.b) * 255) * 1.15f))) : color);
        al_draw_rounded_rectangle(x, y, x + w, y + h, 8, 8, al_map_rgba(255, 255, 255, 40), 1.5f); // borde semitransparente, el 40 en al_map_rgba es el valor alpha de opacidad
        al_draw_text(fuente, al_map_rgb(255, 255, 255), x + w / 2, y + h / 2 - al_get_font_line_height(fuente) / 2,
            ALLEGRO_ALIGN_CENTRE, etiqueta.c_str()); // centra el texto horizontal y verticalmente dentro del boton
    }
};

// Helper: dibuja texto con wrap manual
void dibujarTextoMultilinea(ALLEGRO_FONT* f, ALLEGRO_COLOR c,
    float x, float y, const std::string& texto) {
    std::istringstream ss(texto); // convierte el string en un stream para poder leerlo linea por linea con getline
    std::string linea;
    int lh = al_get_font_line_height(f) + 4; // altura de cada linea mas 4 pixeles de separacion entre lineas
    int i = 0;
    while (std::getline(ss, linea)) {
        al_draw_text(f, c, x, y + i * lh, 0, linea.c_str()); // desplaza cada linea hacia abajo multiplicando el indice por la altura de linea
        i++;
    }
}

//  MAIN – Interfaz por línea de comandos y gui
int main(int argc, char* argv[]) {
    if (argc != 4) { // Verificamos cantidad de argumentos pasada por línea de comandos
        // Inicializar Allegro 
        al_init();
        al_install_keyboard();
        al_install_mouse();
        al_init_font_addon();
        al_init_ttf_addon();
        al_init_primitives_addon();
        al_init_native_dialog_addon();

        const int ANCHO = 700, ALTO = 520;
        ALLEGRO_DISPLAY* display = al_create_display(ANCHO, ALTO);
        al_set_window_title(display, "Compresor Huffman");

        ALLEGRO_EVENT_QUEUE* eq = al_create_event_queue();
        al_register_event_source(eq, al_get_display_event_source(display));
        al_register_event_source(eq, al_get_keyboard_event_source());
        al_register_event_source(eq, al_get_mouse_event_source());

        ALLEGRO_TIMER* timer = al_create_timer(1.0 / 60.0); // timer que dispara 60 veces por segundo para controlar el refresco de pantalla
        al_register_event_source(eq, al_get_timer_event_source(timer));
        al_start_timer(timer);

        // Fuente builtin (no requiere archivo .ttf externo)
        ALLEGRO_FONT* fuenteGrande = al_create_builtin_font();
        ALLEGRO_FONT* fuenteNormal = al_create_builtin_font();
        ALLEGRO_FONT* fuenteChica = al_create_builtin_font();

        // Estado de la UI 
        std::string archivoEntrada = ""; // ruta del archivo seleccionado
        std::string archivoSalida = ""; // ruta del archivo de salida
        std::string mensajeResultado = "Selecciona un archivo de entrada para comenzar.";
        bool resultadoEsError = false;
        bool redibujar = true; // bandera que indica si la pantalla debe volver a dibujarse en el siguiente ciclo del loop

        // Botones 
        Boton btnSelEntrada = { 40,  160, 280, 38, "Seleccionar archivo entrada", al_map_rgb(70, 70, 110) };
        Boton btnSelSalida = { 40,  220, 280, 38, "Seleccionar archivo salida",  al_map_rgb(70, 70, 110) };
        Boton btnComprimir = { 40,  300, 190, 44, "COMPRIMIR",   COLOR_BTN_COMP };
        Boton btnDescomprimir = { 260, 300, 200, 44, "DESCOMPRIMIR",COLOR_BTN_DECOMP };

        std::vector<Boton*> botones = {
            &btnSelEntrada, &btnSelSalida, &btnComprimir, &btnDescomprimir
        };

        // Loop principal 
        bool salir = false;
        while (!salir) {
            ALLEGRO_EVENT ev;
            al_wait_for_event(eq, &ev);

            if (ev.type == ALLEGRO_EVENT_DISPLAY_CLOSE) salir = true;

            if (ev.type == ALLEGRO_EVENT_MOUSE_AXES) {
                float mx = ev.mouse.x, my = ev.mouse.y;
                for (auto* b : botones) b->hover = b->contiene(mx, my);
                redibujar = true;
            }

            if (ev.type == ALLEGRO_EVENT_MOUSE_BUTTON_DOWN && ev.mouse.button == 1) {
                float mx = ev.mouse.x, my = ev.mouse.y;

                // Seleccionar archivo de entrada
                if (btnSelEntrada.contiene(mx, my)) {
                    ALLEGRO_FILECHOOSER* fc = al_create_native_file_dialog(
                        "", "Seleccionar archivo de entrada",
                        "*.*", ALLEGRO_FILECHOOSER_FILE_MUST_EXIST); // FILE_MUST_EXIST impide seleccionar rutas que no existen
                    al_show_native_file_dialog(display, fc);
                    if (al_get_native_file_dialog_count(fc) > 0) { archivoEntrada = al_get_native_file_dialog_path(fc, 0); };
                    al_destroy_native_file_dialog(fc);
                    mensajeResultado = "Entrada: " + archivoEntrada;
                    resultadoEsError = false;
                    redibujar = true;
                }

                // Seleccionar archivo de salida
                if (btnSelSalida.contiene(mx, my)) {
                    ALLEGRO_FILECHOOSER* fc = al_create_native_file_dialog(
                        "", "Guardar archivo como...",
                        "*.*", ALLEGRO_FILECHOOSER_SAVE);
                    al_show_native_file_dialog(display, fc);
                    if (al_get_native_file_dialog_count(fc) > 0) { archivoSalida = al_get_native_file_dialog_path(fc, 0); };
                    al_destroy_native_file_dialog(fc);
                    mensajeResultado = "Salida: " + archivoSalida;
                    resultadoEsError = false;
                    redibujar = true;
                }

                // Comprimir
                if (btnComprimir.contiene(mx, my)) {
                    if (archivoEntrada.empty() || archivoSalida.empty()) {
                        mensajeResultado = "Error: debes seleccionar\narchivo de entrada y salida.";
                        resultadoEsError = true;
                    }
                    else {
                        try {
                            comprimir(archivoEntrada, archivoSalida);
                            mensajeResultado = "Compresion exitosa!";
                            resultadoEsError = false;
                        }
                        catch (std::exception& e) {
                            mensajeResultado = std::string("Error: ") + e.what();
                            resultadoEsError = true;
                        }
                    }
                    redibujar = true;
                }

                // Descomprimir
                if (btnDescomprimir.contiene(mx, my)) {
                    if (archivoEntrada.empty() || archivoSalida.empty()) {
                        mensajeResultado = "Error: debes seleccionar\narchivo de entrada y salida.";
                        resultadoEsError = true;
                    }
                    else {
                        try {
                            descomprimir(archivoEntrada, archivoSalida);
                            mensajeResultado = "Descompresion exitosa!";
                            resultadoEsError = false;
                        }
                        catch (std::exception& e) {
                            mensajeResultado = std::string("Error: ") + e.what();
                            resultadoEsError = true;
                        }
                    }
                    redibujar = true;
                }
            }
            if (ev.type == ALLEGRO_EVENT_TIMER) redibujar = true;

            // Dibujar
            if (redibujar && al_is_event_queue_empty(eq)) { // solo dibuja cuando no hay eventos pendientes para evitar redibujos innecesarios
                redibujar = false;
                al_clear_to_color(COLOR_FONDO);

                // Título
                al_draw_filled_rectangle(0, 0, ANCHO, 110, COLOR_PANEL);
                al_draw_line(0, 110, ANCHO, 110, COLOR_BORDE, 1);
                al_draw_text(fuenteGrande, COLOR_TEXTO,
                    ANCHO / 2, 30, ALLEGRO_ALIGN_CENTRE, "COMPRESOR / DESCOMPRESOR HUFFMAN");
                al_draw_text(fuenteChica, COLOR_SUBTEXTO,
                    ANCHO / 2, 60, ALLEGRO_ALIGN_CENTRE,
                    "Selecciona entrada y salida, luego elige la operacion");
                al_draw_text(fuenteChica, COLOR_SUBTEXTO,
                    ANCHO / 2, 80, ALLEGRO_ALIGN_CENTRE,
                    "Comprimir: cualquier archivo  |  Descomprimir: solo archivos con extensión nueva");

                // Sección de archivos
                al_draw_text(fuenteNormal, COLOR_SUBTEXTO, 40, 135, 0, "Archivos:");

                // Labels de rutas seleccionadas
                std::string lblEntrada = archivoEntrada.empty() ? "(ninguno)" : fs::path(archivoEntrada).filename().string(); // extrae solo el nombre del archivo sin la ruta completa para que quepa en la interfaz
                std::string lblSalida = archivoSalida.empty() ? "(ninguno)" : fs::path(archivoSalida).filename().string();

                // Botón entrada + nombre
                btnSelEntrada.dibujar(fuenteNormal);
                al_draw_text(fuenteChica, COLOR_SUBTEXTO, 340, 172, 0, lblEntrada.c_str());

                // Botón salida + nombre
                btnSelSalida.dibujar(fuenteNormal);
                al_draw_text(fuenteChica, COLOR_SUBTEXTO, 340, 232, 0, lblSalida.c_str());

                // Separador
                al_draw_line(40, 278, ANCHO - 40, 278, COLOR_BORDE, 0.8f);
                al_draw_text(fuenteNormal, COLOR_SUBTEXTO, 40, 285, 0, "Operacion:");

                // Botones de acción
                btnComprimir.dibujar(fuenteNormal);
                btnDescomprimir.dibujar(fuenteNormal);

                // Panel de resultado
                al_draw_filled_rounded_rectangle(40, 370, ANCHO - 40, 480, 8, 8, COLOR_PANEL);
                al_draw_rounded_rectangle(40, 370, ANCHO - 40, 480, 8, 8, COLOR_BORDE, 1);

                ALLEGRO_COLOR cRes = resultadoEsError ? COLOR_ERR : COLOR_OK;
                dibujarTextoMultilinea(fuenteNormal, cRes, 60, 385, mensajeResultado);

                al_flip_display(); // intercambia el buffer trasero con el visible, mostrando todo lo dibujado en este ciclo
            }
        }

        // Cleanup
        al_destroy_font(fuenteGrande);
        al_destroy_font(fuenteNormal);
        al_destroy_font(fuenteChica);
        al_destroy_timer(timer);
        al_destroy_event_queue(eq);
        al_destroy_display(display);

        return 0;

    }

    // LÍNEA DE COMANDO
    std::string modo = argv[1]; // Toma segundo argumento de linea de comando
    std::string entrada = argv[2]; // Toma tercer argumento de linea de comando
    std::string salida = argv[3]; // Toma cuarto argumento de linea de comando

    try {
        if (modo == "c" || modo == "C")
            comprimir(entrada, salida);
        else if (modo == "d" || modo == "D")
            descomprimir(entrada, salida);
        else {
            std::cerr << "Modo inválido. Use 'c' para comprimir o 'd' para descomprimir.\n";
            return 1;
        }
    }
    catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}