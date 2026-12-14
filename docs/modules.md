# Moduli i konfiguracija — faza 12

Jedan fajl predstavlja jedan modul. Primer projekta:

    geometry/point.kln
    main.kln

geometry/point.kln:

    module geometry.point
    pub struct Point { x: i32, y: i32 }
    fn components(value: Point) -> i32 { return value.x + value.y }
    pub fn sum(value: Point) -> i32 { return components(value) }

main.kln:

    module main
    import geometry.point
    fn main() -> i32 { return point.sum(point.Point{x: 3, y: 4}) }

Poslednja komponenta importa je lokalni namespace alias. Pub otvara funkcije,
strukture i unije drugim modulima; ostale deklaracije su privatne. Helper u
primeru ostaje privatan. Nominalni tip uključuje modul, pa identične strukture
iz različitih modula nisu isti tip. Deljeni transitive import učitava se jednom.

Importi se rešavaju pre provere tipova, pa mogu stajati među top-level
deklaracijama. Module header je prvi, posle komentara/praznih redova. Stari
entry fajlovi bez header-a ostaju dozvoljeni. Uvezeni fajl mora navesti svoje
tačno ime. Ciklični importi i dva importa sa istim lokalnim aliasom su greške.
Lokalna promenljiva ne može prekriti alias. Builtin str ostaje tip i kada je
uvezen namespace std.str; tačka jasno bira pristup članu modula.

Import geometry.point traži geometry/point.kln u -I korenima, zatim u korenu
entry projekta. Kod module app.main, app/main.kln određuje koren iznad app/.
Bez tog poklapanja koristi se direktorijum entry fajla. Nema mrežnog lookup-a.

    ./klinc -I . examples/modules/main.kln -o /tmp/klin-modules.s
    as /tmp/klin-modules.s -o /tmp/klin-modules.o
    ld /tmp/klin-modules.o -o /tmp/klin-modules
    /tmp/klin-modules
    echo $?

Primer vraća 7. Programi sa C deklaracijama koriste cc umesto ld, kao ranije.
Samo entry modul daje startup main; main u importu ostaje obična funkcija.
--lib dozvoljava modularnu biblioteku bez entry point-a. Export ostaje odvojeno
C ime simbola, a dupli export simboli su greške i preko granica modula.

## Konfiguracione grane

@debug je bool i prati -release. @os i @arch su različiti platform tipovi;
ovaj backend daje .linux i .x86_64. Drugi imenovani target-i služe izboru
platformskog koda, ne predstavljaju dodatne backend-e.

    if @os == .linux {
        import platform.linux_io
    } else {
        import platform.other_io
    }

Konfiguracioni uslovi podržavaju ==, !=, not, and/or i bool literale. Poznata
grana bira se pre deklaracija i učitavanja importa; isključeni import se ne
otvara. U funkciji blok zadržava svoj leksički opseg. Else-if lanac nastavlja
konfiguracioni izbor. Uslov sa runtime promenljivom ostaje runtime if, a običan
if true i dalje proverava obe grane. Ovo nije opšti comptime ili optimizacioni
prolaz. Izvor ostaje leksički ispravan i svaki fajl samostalno balansira vitičaste zagrade.

Dijagnostika iz importa prikazuje njegovu putanju, stvarni red, tekst i caret.
Token bafer raste u areni i više nema prethodni limit od 4096 tokena po projektu.
`make test` obuhvata jezičke testove i posebne multi-file/C library provere.
