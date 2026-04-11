#include "stdio.h"
#include "stdbool.h"

int main(int argc, char *argv[])
{
	unsigned char challenge, ram_28, ram_29, ram_2a;
	bool all = false;

	if (argc <= 1) {
		printf("Usage: %s <challenge> | all\n", argv[0]);
		printf("challenge: xx = two letters shown on the phone (Pxx)\n");
		printf("all: Print all codes\n");
		return 0;
	}

	if (argv[1][0] == 'a' && argv[1][1] == 'l' && argv[1][2] == 'l') {
		all = true;
		challenge = 0;
	} else {
		if (argv[1][0] < 'A' || argv[1][0] > 'P' || argv[1][1] < 'A' || argv[1][1] > 'P' || argv[1][2] != '\0') {
			printf("Error: Use the two letters shown on the phone after the 'P' at command line!\n");
			return -1;
		}
		challenge = (argv[1][0] - 'A') << 4;
		challenge |= argv[1][1] - 'A';
	}

again:
	ram_28 = challenge;
	ram_29 = 'E';
	ram_2a = 'P';

//	printf("Challenge binary: 0x%02x\n", ram_28);

	if (ram_28 != 0) {              // mov A, RAM_28  +  jz code_1219 (Einstiegsprüfung)
	    do {                        // code_11F9:
		unsigned char a = 0;    // clr A

		// Prüfe Bit 0 von RAM_2A
		if (!(ram_2a & 0x01)) { // jnb RAM_2A.0, code_11FE
		    goto code_11FE;
		}
		a++;                    // inc A

	code_11FE:
		// Prüfe Bit 3 von RAM_29
		if (!(ram_29 & 0x08)) { // jnb RAM_29.3, code_1202
		    goto code_1202;
		}
		a++;                    // inc A

	code_1202:
		// Prüfe Bit 5 von RAM_29
		if (!(ram_29 & 0x20)) { // jnb RAM_29.5, code_1206
		    goto code_1206;
		}
		a++;                    // inc A

	code_1206:
		// Prüfe Bit 6 von RAM_29
		if (!(ram_29 & 0x40)) { // jnb RAM_29.6, code_120A
		    goto code_120A;
		}
		a++;                    // inc A

	code_120A:
		// Das unterste Bit des Ergebnisses (Parität) ins Carry-Flag
		int carry = (a & 0x01); // mov C, ACC0

		// 16-Bit Rechts-Shift über RAM_29 und RAM_2A mit Carry
		// Erst RAM_29:
		int next_carry = (ram_29 & 0x01);      // Merken für das nächste Register
		ram_29 = (ram_29 >> 1) | (carry << 7); // mov A, RAM_29 + rrc A + mov RAM_29, A

		// Dann RAM_2A:
		ram_2a = (ram_2a >> 1) | (next_carry << 7); // mov A, RAM_2A + rrc A + mov RAM_2A, A

		ram_28--;               // djnz RAM_28, code_11F9 (Teil 1: Dekrement)
	    } while (ram_28 > 0);       // djnz RAM_28, code_11F9 (Teil 2: Sprung)
	}
	// code_1219: hier geht es weiter

//	printf("Shift register after challenge: low=0x%02x high=0x%02x\n", ram_29, ram_2a);

	printf("P%c%c => Q%c%c%c%c", (challenge >> 4) + 'A', (challenge & 0xf) + 'A',(ram_29 >> 4) + 'A', (ram_29 & 0xf) + 'A', (ram_2a >> 4) + 'A', (ram_2a & 0xf) + 'A');

	if (all && challenge < 255) {
		printf("%s", ((challenge % 5) == 4) ? "\n" : "    ");
		challenge++;
		goto again;
	}

	printf("\n");

	return 0;
}
