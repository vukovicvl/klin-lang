# Tipizirane greške — faza 10

T!E je rezultat koji sadrži T ili varijantu imenovane unije grešaka E.
ok(value) pravi uspeh u očekivanom T!E kontekstu, a ok() uspešan void.
Eksplicitni oblik je T!E(value) ili T!E(E.Variant{...}) za grešku.

    union ReadError { Missing: void, Invalid: { code: i32 } }
    fn read_value(found: bool) -> i32!ReadError {
        if found { return ok(7) }
        return i32!ReadError(ReadError.Missing{})
    }
    fn twice() -> i32!ReadError {
        value := try read_value(true)
        return ok(value * 2)
    }

try daje T na uspehu, a grešku odmah vraća iz tekuće funkcije. Funkcija mora
vraćati T!E sa istom nominalnom unijom E; njen uspešni tip može biti drugačiji.
Propagacija prilagođava raspored payload-a umesto kopiranja pogrešnog kontejnera.
Lokalna obrada može dati else return ili vezati grešku:

    value := read_value(false) else |problem| {
        switch problem {
            Missing => return
            Invalid invalid => return
        }
    }

U ovom primeru pozivajuća funkcija vraća void. U funkciji koja vraća vrednost
return mora dati tu vrednost. Non-void handler mora završiti return/break/continue
na svakoj putanji; void handler može završiti normalno. Error binding postoji samo
u handler-u. Else blok izvršava se samo za grešku.

Switch result ima ok value i sve varijante E; važi postojeća provera iscrpnosti.
Neobrađen rezultat mora se sačuvati, vratiti ili eksplicitno odbaciti kroz
_ = function(). Nema implicitnog pretvaranja obične vrednosti u rezultat.
Ako je T takođe E, ok bira uspeh, a eksplicitni cast grešku.

Slice/array su uspešni tipovi u []u8!E i [6]i32!E; grupisanje tipova dozvoljava
npr. ?(i32!E). Rezultat koristi isti SysV integer aggregate ABI kao unije:
tag 0 za ok, ordinal greške iz E plus jedan za grešku. Dodavanje ok može
proširiti tag sa u8 na u16. Nevažeći tag zaustavlja obradu u oba režima.

Primer [checked_read.kln](../examples/checked_read.kln) čita jedan blok do
64 bajta sa standardnog ulaza i vraća dužinu, odnosno kod 1 za read grešku:

    ./klinc examples/checked_read.kln -o /tmp/klin-read.s
    cc /tmp/klin-read.s -o /tmp/klin-read
    printf 'Klin\n' | /tmp/klin-read
    echo $?

Izlazni kod je 5. Prazan ulaz daje 0. C/ABI provere pokrivaju pozive u oba
smera, try, različite uspešne tipove, velike rezultate i tag sa 257 varijanti.
Čišćenje pri svim izlazima dodaje naredna defer faza.
