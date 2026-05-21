<p align="center">
<img width="781" height="620" alt="ss" src="https://github.com/user-attachments/assets/b9466497-aa12-47bd-a017-201ec59fbfb5" />
</p>

# VerifySN

 A tool for quickly verifying files. You can hash and compare dozens or even hundreds of gigabytes in seconds.


````
Usage: program.exe [--output file] [options] filepath

      --save    or -s : save hashes
      --compare or -c : compare hashes
      --list    or -l : list saved hashes
      --output  or -o : custom hash file path (default: hash.txt)

Examples:
  verifysn.exe --save "gcc"
  verifysn.exe --compare "gcc"
  verifysn.exe --list
  verifysn.exe "gcc"

  # custom hash file
  verifysn.exe --output hashes\gcc.txt --save "gcc"
  verifysn.exe --output hashes\gcc.txt --compare "gcc"
````

>[!WARNING]
> Not guaranteed for highly secure tasks.

# Demo
<p align="center">
<img alt="demo" src="https://github.com/user-attachments/assets/7f795801-e76f-4942-aa75-6aa93a2645c3" />
</p>

## **Installation**

### Cmake (Default)
~~~bash
git clone https://github.com/d06i/verifySN.git
cd verifySN
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
~~~

## Credits
 -  https://github.com/ekpyron/xxhashct
 -  https://github.com/agauniyal/rang