# Slice i str — lokalna upotreba

Faza 7 dodaje `[]T`, `str`, sečenje, string literale i `for value in slice`.
Platforma ostaje Linux x86-64, sa SysV AMD64 ABI-jem.

## Pogled na niz

```text
fn sum(values: []i32) -> i32 {
    total := 0
    for value in values { total += value }
    return total
}

fn main() -> i32 {
    values := [1, 2, 3, 4]
    middle := values[1..3]
    middle[0] = 7
    return sum(values[..])
}
```

Rezultat je 15. Slice čuva pokazivač i dužinu; elementi se ne kopiraju.
Izmena `middle[0]` menja `values[1]`. Kopiranje slice promenljive kopira
samo deskriptor. Array ne prelazi automatski u slice: koristi se `[..]`.

Svi oblici su podržani:

| Izraz | Značenje |
|---|---|
| `values[..]` | svi elementi |
| `values[1..3]` | indeksi 1 i 2 |
| `values[1..]` | od indeksa 1 do kraja |
| `values[..3]` | prva tri elementa |
| `values[values.len..]` | prazan pogled na kraju |

Indeksi i granice prihvataju celobrojne tipove. `.len` slice-a je `u64`,
a postojeći `.len` fiksnog niza ostaje `i32`. Promenljive se ne konvertuju
implicitno: pri poređenju različitih tipova koristi se eksplicitan cast.
`for index in 0..text.len` podržava kontekstualni `u64` početni literal.

`.ptr` je nenulti pokazivač na prvi element, odnosno adresu kraja za prazan
pogled. `.ptr` i `.len` su svojstva za čitanje. Slice zahteva inicijalizaciju;
za prazan pogled može se koristiti `empty_array[..]` ili, za bajtove, `""`.
Pogled ne produžava život memorije: njegov izvor mora ostati živ tokom upotrebe.

## Stringovi su bajtovi sa dužinom

```text
text: str = "Klin"
bytes: []u8 = text
first := text[0]       // u8, vrednost 'K'
tail := text[1..]      // str, dužina 3u64
for byte in text { }
```

`str` i `[]u8` su isti tip. UTF-8 se čuva kao niz bajtova: `"ž".len` je 2,
a indeksiranje ne dekodira Unicode znakove. Podržani su osnovni escape-ovi:
`\0`, `\n`, `\r`, `\t`, `\\`, `\'` i `\"`. Ugrađena nula pripada dužini.
Nema implicitnog završnog nul-bajta ni skrivene heap alokacije.

Literali imaju zasebnu statičku memoriju po mestu u izvoru. Ona je promenljiva,
jer `str` predstavlja isti tip kao promenljivi `[]u8`, bez `const` tipa u v1.
Ponovni poziv funkcije koja vraća isti literal vidi prethodne izmene njegovih
bajtova. Dva odvojena mesta sa istim tekstom ne dele memoriju.

`for value in slice` kopira vrednost elementa na početku svake iteracije.
Promena `value` ne dodeljuje novi izvorni element; kroz slice se izvor može
menjati eksplicitno. Deskriptor i dužina za petlju snimaju se jednom, pa
promena izvorne slice promenljive ne menja opseg započete petlje.

## Debug i release

Bez zastavice, neispravan indeks ili granice sečenja zaustavljaju program
signalom SIGILL. Proverava se `0 <= start <= end <= length`, odnosno
`0 <= index < length`, uz svih 64 bita.

```sh
./klinc -release examples/word_count.kln -o /tmp/klin-words.s
cc /tmp/klin-words.s -o /tmp/klin-words
```

`-release` izostavlja te provere i debug proveru prinudnog razmotavanja `.!`.
Ne pokreće optimizacije i ne menja obaveznu proveru `if pointer := optional`.
Redosled i broj izvršavanja izraza ostaju isti. Neispravni indeksi i razmotavanje
`nothing` u tom režimu nemaju garantovano ponašanje.

## Brojanje reči

Iz foldera `klin/`:

```sh
make
./klinc examples/word_count.kln -o /tmp/klin-words.s
cc /tmp/klin-words.s -o /tmp/klin-words
printf 'Klin broji cetiri reci.\n' | /tmp/klin-words
/tmp/klin-words < /putanja/do/teksta.txt
```

Prva komanda sa ulazom ispisuje `4`. Primer čita standardni ulaz u blokovima
od 4096 bajtova, zadržava stanje reči između blokova i razlikuje šest ASCII
whitespace bajtova. UTF-8 tekst obrađuje bajtovski; Unicode razmake ne klasifikuje.
Prazan ulaz daje `0`, uspeh kod 0, a neuspešno čitanje kod 1.

## C granica

Slice ima 16 bajtova i poravnanje 8:

```c
struct IntSlice {
    int32_t *ptr;
    uint64_t len;
};
```

Ovaj C struct odgovara jednom Klin `[]i32` argumentu ili rezultatu. Troši
dva dostupna celobrojna registra ili se ceo prenosi stekom; mali povratni
rezultat koristi RAX/RDX. C pozivalac mora dati važeći nenulti pokazivač i
dužinu za odgovarajuću memoriju, uključujući nenultu adresu za prazan slice.

Postojeći C API koji prima odvojeni pokazivač i dužinu poziva se sa `.ptr`
i `.len`, kao u [strings_c.kln](../examples/strings_c.kln). `str` se ne
prosleđuje kao C `char *` niti se automatski završava nulom. Za `puts` ostaje
primer sa eksplicitnim terminatorom [hello_c.kln](../examples/hello_c.kln).
Alokatorski `cstr` helper pripada kasnijoj standardnoj biblioteci; ovde nema
ugrađene funkcije koja neprimetno alocira kopiju.

`make test` obuhvata jezičke testove, nezavisne C provere rasporeda i ABI-ja,
debug/release granice, UTF-8 i tačan izlaz oba izvršiva primera.
