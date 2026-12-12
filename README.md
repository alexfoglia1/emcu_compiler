# eC per EMCU

Bozza C++17 senza dipendenze Qt. Il driver accetta un solo percorso e legge
il file in memoria. Nessuna fase del compilatore è implementata. Il codice
di uscita è 1 per uso errato o errore di I/O, 2 dopo una lettura riuscita.
Lo 0 è riservato alla futura generazione del file assembly.

## Build

Dalla directory ec, con configurazione in `ec/CMakeLists.txt`:

```sh
cmake -S . -B build
cmake --build build --config Debug
```

Con Visual Studio il comando previsto è `build\Debug\ecc.exe prova.ec`.
Con un generatore a configurazione singola usare `./build/ecc prova.ec`.

## Percorso di sviluppo

- `ec/src/main.cpp` contiene la lettura e l'ordine delle operazioni.
- `ec/include/ec/model.hpp` contiene le strutture dati di sorgente, token e AST.
- `ec/include/ec/pipeline.hpp` contiene le firme delle fasi e i relativi TODO.
  Si possono aggiungere le implementazioni una per volta in `ec/src/`,
  registrando i nuovi sorgenti in `ec/CMakeLists.txt`.

Il primo traguardo suggerito è trasformare `void main() {}` in un .S
assemblabile. Poi aggiungere espressioni e assegnamenti, controllo di flusso,
funzioni e infine indicizzazione dei vettori.

## Confini proposti

Un solo file radice. Gli eventuali include confluiscono nella stessa unità
di traduzione. Nessuna compilazione separata. Il preprocessore prevede solo
`#include` e `#define`. Come primo passo si possono limitare le macro a quelle
senza parametri e gli include a percorsi relativi al file che li contiene.

Il parser dovrà riconoscere if, else if, else, while, for, blocchi,
dichiarazioni, chiamate e definizioni di funzioni. L'AST prevede anche
assegnamenti e return per poter esprimere i cicli e restituire risultati.
Una chiamata è un'espressione, utilizzabile anche come istruzione.
Un else if è un if nel ramo alternativo. Il for conserva separatamente
inizializzazione, condizione e aggiornamento.

Tipi proposti: int8_t, uint8_t, int16_t, uint16_t, int32_t, uint32_t,
char e vettori monodimensionali di lunghezza costante. Solo i risultati
di funzione possono essere void. L'entry point deve essere unico e avere
firma esatta `void main()`. Restano da scegliere segno di char, promozioni,
passaggio di vettori e convenzione di chiamata.

## Backend EMCU

- Generare testo assembly con label simboliche e direttive di sezione.
  L'assembler EMCU produce l'EELF. Un label non occupa memoria.
- Porre lo startup all'inizio della sezione .text anche se main è definito
  dopo altre funzioni. Prevedere un punto di arresto al ritorno di main.
- Trattare FP come base dello stack. Concordare salvataggio dei registri,
  inclusa RA nelle funzioni che effettuano altre JAL o INT.
- Gestire estensione del segno o con zeri, troncamenti e confronti unsigned
  in modo coerente con le istruzioni disponibili sulla CPU.
- Con la mappa attuale la finestra applicativa è [0x1000, 0x10000).
  Sottrarre lo spazio usato da eventuale firmware residente. Il limite
  inferiore da solo non protegge il firmware. Le basi sono parametri
  del target, senza indirizzi predefiniti imposti dal compilatore.
- Calcolare il testo in base alle istruzioni effettive da 13 byte.
  Controllare le sovrapposizioni usando intervalli con estremo finale escluso.
