## Build and run locally

```sh
nix develop .#web -c web/build.sh 
python3 -m http.server -d web/dist 8000
```
