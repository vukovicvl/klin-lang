# Opcione vrednosti — faza 9

`?T` čuva prisutan T ili nothing. Podržani su svi dosadašnji tipovi,
uključujući strukture, unije, nizove, slice/str, void i ugnježdene optionals.

```text
fn first(values: []i32) -> ?i32 {
    if values.len == 0 { return nothing }
    return ?i32(values[0])
}
fn main() -> i32 {
    values := [7, 8]
    if value := first(values[..]) { return value }
    return 0
}
```

Konstrukcija je eksplicitna: `?i32(7)`, `?str("Klin")`, `?Point(Point{...})`.
Payload mora imati tačan tip. Literali dobijaju kontekst širine i elemenata;
postojeće vrednosti se ne konvertuju implicitno. `nothing` zahteva očekivan
opcioni tip. Deklaracija `value: ?T` inicijalizuje odsustvo.

`if value := optional` uvodi kopiju payload-a samo u uspešnoj grani. Nula,
false, prazan niz i prazan string i dalje su prisutne vrednosti. Ime nije
vidljivo u else ili posle if-a; postojeća zabrana shadowing-a ostaje.

`optional orelse fallback` lenjo daje vrednost tipa T. Fallback se izvršava
samo za nothing. `optional.!` proverava prisustvo u debug režimu; -release
izostavlja tu proveru. `value == nothing` i `value != nothing` proveravaju
prisustvo, bez poređenja payload-a. Isti mehanizam je iscrpan switch:

```text
switch first(values[..]) {
    has value => return value
    nothing => return 0
}
```

Rezultat ?T mora da se obradi, sačuva ili vrati. `_ = f()` ga eksplicitno
odbacuje. `?void(work())` izvršava work i označava prisustvo; void nema vrednost
za binding i obrađuje se switch-em bez payload promenljive.
`??i32(?i32(nothing))` ima prisutan spoljašnji i odsutan unutrašnji nivo.

`?*T` ostaje jedan pokazivač od 8 bajtova, sa NULL kao nothing. Ostali ?T
imaju u8 tag (nothing=0, has=1), poravnanje i payload. Na Linux x86-64,
?i32 ima 8, ?i64 16, ?bool 2, ?void 1, a ?str 24 bajta. `??*T` ima 16.
C tip za ?i32 je struct sa `uint8_t tag; int32_t value;`. Aktivni payload,
potpisi i ručni pointer/lifetime ugovori moraju biti tačni. Nevažeći tag
zaustavlja checked if, orelse, poređenje i switch u oba režima.

Primer [find_max.kln](../examples/find_max.kln) radi i za prazan ulaz:

```sh
./klinc examples/find_max.kln -o /tmp/klin-max.s
as /tmp/klin-max.s -o /tmp/klin-max.o
ld /tmp/klin-max.o -o /tmp/klin-max
/tmp/klin-max
echo $?
```

Izlazni kod je 9. `make test` obuhvata jezičke testove i dodatne C/ABI
provere scalar/aggregate/void/nested vrednosti u debug i release režimu.
