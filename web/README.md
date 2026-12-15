## Build and run locally

```sh
nix develop .#web -c web/build.sh 
python3 -m http.server -d web/dist 8000
```

## Deploy

Pushing to `main` builds the site and deploys `web/dist/` to **Azure Static Web Apps**
(`.github/workflows/web-azure.yml`). It needs the repo secret
`AZURE_STATIC_WEB_APPS_API_TOKEN`, the deployment token from the Static Web App in the Azure Portal.
`public/staticwebapp.config.json` makes Azure serve `.wasm` and `.nes` files with the right types.
