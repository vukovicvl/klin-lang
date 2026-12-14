/* The compiler implementation is Klin; C supplies the standard argc/argv entry. */
extern int klin_main(int argc, char **argv);

int main(int argc, char **argv) {
    return klin_main(argc, argv);
}
