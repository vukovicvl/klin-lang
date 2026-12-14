# Defer — faza 11

Defer zakazuje funkcijski poziv za kraj tekućeg leksičkog opsega:

    memory := malloc(8)
    if pointer := memory {
        defer free(memory)
        // rad sa pointer-om
        return
    }

Pozivi se izvršavaju obrnutim redosledom. Argumenti se izračunavaju pri izlazu,
pa vide tadašnje vrednosti promenljivih. Imena se razrešavaju na mestu defer-a.
Defer u preskočenoj grani ili posle već izvršenog return-a ne radi.

Čišćenje se izvršava na kraju bloka, kroz return, break, continue, else handler
i try propagaciju. Loop skok čisti samo opsege unutar te petlje. Switch grana
ima svoj opseg i kada sadrži samo jednu defer naredbu. Petlja izvršava svoje
defer-e na kraju svake iteracije. Vrednost return izraza snima se pre čišćenja,
uključujući velike strukture, optionals i error rezultate.

Defer zahteva funkcijski poziv. Ako poziv vraća must-use opcioni ili error
rezultat, obrada mora biti eksplicitna u wrapper funkciji, pa se defer-uje taj
wrapper. Try u argumentima deferred poziva ostaje eksplicitna propagacija;
ranije izvršeni defer-i se ne ponavljaju. OS signal i trap ne pokreću unwinding.

Primer [defer_cleanup.kln](../examples/defer_cleanup.kln) alocira memoriju,
proverava NULL, zakazuje free i vraća vrednost sačuvanu pre oslobađanja:

    ./klinc examples/defer_cleanup.kln -o /tmp/klin-cleanup.s
    cc /tmp/klin-cleanup.s -o /tmp/klin-cleanup
    /tmp/klin-cleanup
    echo $?

Izlazni kod je 7. Pravila su ista u debug i release režimu. Make test sada
obuhvata jezičke testove i C/ABI provere redosleda, snapshot-a rezultata,
dubine privremenog steka i zatvaranja stvarnih pipe deskriptora.
