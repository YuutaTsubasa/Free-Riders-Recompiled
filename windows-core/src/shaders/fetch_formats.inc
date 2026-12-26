    switch (format) {
    case 2: return 1;
    case 6: case 7: case 16: case 17: case 25: case 31: case 33: case 36: case 64: case 65: return 4;
    case 26: case 32: case 34: case 37: return 8;
    case 57: return 12;
    case 35: case 38: return 16;
    }
    return 0;
