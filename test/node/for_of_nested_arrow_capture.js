function checkIds(ids) {
  if (ids.length !== 3 || ids[0] !== 1 || ids[1] !== 2 || ids[2] !== 3)
    throw new Error('iteration captured the wrong binding');
}

const starts = [{ id: 1 }, { id: 2 }, { id: 3 }];
const completes = [{ id: 1 }, { id: 2 }, { id: 3 }];
const seen = [];

for (const complete of completes) {
  const match = starts.find((start) => start.id === complete.id);
  seen.push(match.id);
}

checkIds(seen);

async function runAsync() {
  await Promise.resolve();
  const asyncSeen = [];
  for (const complete of completes) {
    const match = starts.find((start) => start.id === complete.id);
    asyncSeen.push(match.id);
  }
  checkIds(asyncSeen);
}

async function main() {
  await runAsync();
  console.log('for-of nested arrow capture ok');
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
