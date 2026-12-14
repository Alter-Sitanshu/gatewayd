from fastapi import FastAPI

id: int = int(input("Enter server id: "))

app = FastAPI()

@app.get("/")
def health():
    return "hello world"